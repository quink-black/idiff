#include "app/ui/inspector.h"

#include "app/app.h"               // ImageEntry, Measurement
#include "app/metrics_panel.h"
#include "app/pixel_inspector_panel.h"
#include "app/properties_panel.h"
#include "app/viewport.h"
#include "core/image.h"
#include "domain/selection_model.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace idiff {

namespace {

void render_preview(const ImageEntry& entry, ImVec2 space) {
    if (!entry.texture || entry.texture_dirty || !entry.image) {
        ImGui::TextDisabled("Preview unavailable");
        return;
    }
    const auto& info = entry.image->info();
    const float w = static_cast<float>(info.display_width());
    const float h = static_cast<float>(info.display_height());
    if (w <= 0 || h <= 0) return;
    const float scale = std::min(space.x / w, space.y / h);
    const ImVec2 size(w * scale, h * scale);
    const auto pos = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(pos.x + (space.x - size.x) * 0.5f,
                               pos.y + (space.y - size.y) * 0.5f));
    ImGui::Image((ImTextureID)(uintptr_t)entry.texture, size);
}

void render_histogram(ImageEntry& entry, float height) {
    if (const auto* hist = entry.still_histogram()) {
        MetricsPanel::draw_histogram(*hist, height);
    } else {
        ImGui::TextDisabled("Histogram unavailable");
    }
}

void render_stack(const InspectorInputs& in, bool histograms) {
    if (!in.viewport_slot_to_entry || !in.stack_order) return;
    const auto& slots = *in.viewport_slot_to_entry;
    auto& order = *in.stack_order;
    // Slot 0 is always the reference. Replacing a Pairwise candidate
    // preserves its slot and therefore its position, size and open state.
    if (order.size() != slots.size()) {
        order.resize(slots.size());
        std::iota(order.begin(), order.end(), 0);
    }
    if (slots.empty()) {
        ImGui::TextDisabled("Select media to compare.");
        return;
    }

    int from = -1, to = -1;
    bool any_visible = false;
    ImGui::BeginChild(histograms ? "##histograms" : "##previews");
    for (int row = 0; row < static_cast<int>(order.size()); ++row) {
        const int slot = order[row];
        auto& entry = (*in.entries)[slots[slot]];
        if (histograms && !entry.is_still_image()) continue;
        any_visible = true;
        ImGui::PushID(slot);
        std::string label = (slot == 0 ? "[Ref] " : "") + entry.display_label + "###media";
        const bool open = ImGui::CollapsingHeader(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::SetItemTooltip("%s\nDrag to reorder", entry.path.c_str());
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("INSPECTOR_ROW", &row, sizeof(row));
            ImGui::TextUnformatted(entry.display_label.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("INSPECTOR_ROW")) {
                from = *static_cast<const int*>(payload->Data);
                to = row;
            }
            ImGui::EndDragDropTarget();
        }
        if (open) {
            ImGui::SetNextWindowSizeConstraints(ImVec2(0, 60), ImVec2(FLT_MAX, FLT_MAX));
            if (ImGui::BeginChild("##content", ImVec2(0, histograms ? 120 : 200),
                                  ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings)) {
                const auto space = ImGui::GetContentRegionAvail();
                if (histograms) render_histogram(entry, space.y);
                else render_preview(entry, space);
            }
            ImGui::EndChild();
        }
        ImGui::PopID();
    }
    if (!any_visible) ImGui::TextWrapped("Select a still image to view its histogram.");
    ImGui::EndChild();
    if (from >= 0 && from < static_cast<int>(order.size()) && from != to) {
        const int slot = order[from];
        order.erase(order.begin() + from);
        order.insert(order.begin() + to, slot);
    }
}

} // namespace

void render_right_sidebar(const InspectorInputs& in) {
    auto& entries = *in.entries;
    const auto& selection = *in.selection;

    ImGui::SetNextWindowSize(ImVec2(300, 400), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Inspector", in.show_inspector)) {
        ImGui::End();
        return;
    }

    // Resolve the reference index via the shared helper so the
    // inspector matches the viewport / image list labeling.  The
    // first partner (the smallest selected index that is not the
    // reference) feeds the side-by-side Properties / Metrics views
    // below.
    int ref_idx = -1;
    if (in.get_ref_index) in.get_ref_index(ref_idx);

    auto get_entry = [&](int idx) -> const ImageEntry* {
        if (idx < 0 || idx >= static_cast<int>(entries.size())) return nullptr;
        return &entries[idx];
    };
    const ImageEntry* entry_ref = get_entry(ref_idx);

    // disp_ref feeds the Metrics tab, which compares every partner
    // against the reference's display (upscaled) image.
    const Image* disp_ref = entry_ref
        ? (entry_ref->display_image ? entry_ref->display_image.get()
                                    : entry_ref->image.get())
        : nullptr;

    // Sub-panel selection.  We keep a local mirror of *in.current_panel
    // when the host did not supply persistent storage so the user can
    // still switch tabs within a session, and avoids null deref below.
    static int s_local_panel = 0;
    int* current_panel = in.current_panel ? in.current_panel : &s_local_panel;
    // Out-of-range values (e.g. an old settings file written before a
    // panel was added or removed) clamp back to Properties so the
    // dropdown is not blank.
    if (*current_panel < 0 || *current_panel > 6) *current_panel = 0;

    // Single dropdown replaces the previous BeginTabBar so each
    // sub-panel gets the full vertical extent of the inspector
    // window -- crucial for dense tables like Pixel.
    int prev_panel = *current_panel;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::Combo("##inspector_panel", current_panel,
                 "Properties\0Pixel\0Metrics\0Statistics\0Measurements\0Histograms\0Stacked Images\0\0");
    if (*current_panel != prev_panel && in.on_panel_changed) {
        in.on_panel_changed();
    }
    ImGui::Separator();

    switch (*current_panel) {
        case 0: { // Properties
            if (in.properties_panel) {
                // Build the (label, image) list in viewport order:
                // reference first (labeled "A"), then any other
                // selected entries labeled "B", "C", ... so the
                // Properties view shows every comparison image, not
                // just A and the first partner.  This matches what
                // the viewport draws and what the Pixel / Statistics
                // tabs already do.
                std::vector<PropertiesEntry> props;
                auto add_entry = [&](int idx, const char* slot_label) {
                    if (idx < 0 ||
                        idx >= static_cast<int>(entries.size())) return;
                    const auto& e = entries[idx];
                    const Image* native = e.image.get();
                    const Image* disp = e.display_image
                                            ? e.display_image.get()
                                            : e.image.get();
                    props.push_back({slot_label, e.display_label.c_str(),
                                     native, disp});
                };
                add_entry(ref_idx, "A");
                char slot_label[2] = {'B', '\0'};
                for (int s : selection.indices()) {
                    if (s == ref_idx) continue;
                    add_entry(s, slot_label);
                    // Advance "B" -> "C" -> ... ; clamp at "Z" so we
                    // never overflow the 2-byte buffer.  Selections
                    // beyond 25 partners just reuse "Z".
                    if (slot_label[0] < 'Z') ++slot_label[0];
                }
                in.properties_panel->render_inline(props);
            } else {
                ImGui::TextDisabled("Properties panel unavailable.");
            }
            break;
        }
        case 1: { // Pixel
            if (in.pixel_panel) {
                // Build the (label, image) list in viewport order:
                // reference first, then any other selected entries in
                // natural order.  This matches what the viewport draws
                // and what the existing Metrics tab uses.
                std::vector<std::pair<std::string, const Image*>> samples;
                auto add_entry_native = [&](int idx) {
                    if (idx < 0 ||
                        idx >= static_cast<int>(entries.size())) return;
                    const auto& e = entries[idx];
                    const Image* native = e.image.get();
                    if (!native) return;
                    samples.emplace_back(e.display_label, native);
                };
                add_entry_native(ref_idx);
                for (int s : selection.indices()) {
                    if (s == ref_idx) continue;
                    add_entry_native(s);
                }
                PixelInspectorInputs pix_in;
                pix_in.samples = std::move(samples);
                in.pixel_panel->render(pix_in);
            } else {
                ImGui::TextDisabled("Pixel panel unavailable.");
            }
            break;
        }
        case 2: { // Metrics
            if (in.metrics_panel) {
                // Multi-image metrics: compare the reference image
                // against every other selected entry.  Rows follow the
                // same order as the viewport cells and as
                // diff_service_->slots(), so the visual/spatial layout
                // and the metrics table stay in lockstep.
                std::vector<std::pair<std::string, const Image*>> partners;
                auto add_partner = [&](int idx) {
                    if (idx < 0 ||
                        idx >= static_cast<int>(entries.size())) return;
                    const auto& e = entries[idx];
                    const Image* disp = e.display_image
                                            ? e.display_image.get()
                                            : e.image.get();
                    if (!disp) return;
                    partners.emplace_back(e.display_label, disp);
                };
                for (int s : selection.indices()) {
                    if (s == ref_idx) continue;
                    add_partner(s);
                }
                in.metrics_panel->render_pair_metrics(disp_ref, partners);
            } else {
                ImGui::TextDisabled("Metrics panel unavailable.");
            }
            break;
        }
        case 3: { // Statistics
            if (in.metrics_panel) {
                // Gather all selected images with their names for per-image stats
                std::vector<StatisticsEntry> stat_images;

                // Reference first, then remaining selected (same order
                // as viewport).
                auto add_entry = [&](int idx, const char* prefix) {
                    if (idx < 0 || idx >= static_cast<int>(entries.size())) return;
                    const auto& e = entries[idx];
                    const Image* disp = e.display_image ? e.display_image.get()
                                                        : e.image.get();
                    if (!disp) return;
                    std::string label = prefix
                        ? (std::string("[") + prefix + "] " + e.display_label)
                        : e.display_label;
                    stat_images.push_back({std::move(label), disp, e.is_still_image()});
                };

                add_entry(ref_idx, "Ref");
                for (int s : selection.indices()) {
                    if (s == ref_idx) continue;
                    add_entry(s, nullptr);
                }

                in.metrics_panel->render_statistics(stat_images);
            } else {
                ImGui::TextDisabled("Statistics panel unavailable.");
            }
            break;
        }
        case 4: { // Measurements
            if (in.properties_panel && in.viewport &&
                in.viewport_slot_to_entry) {
                // Build slot labels in the same order viewport_slot_to_entry
                // was populated by render_viewport, so
                // Measurement.source_cell_index resolves to the right image
                // name.  Keep the strings alive for the duration of the call.
                const auto& slot_to_entry = *in.viewport_slot_to_entry;
                std::vector<std::string> slot_storage;
                std::vector<const char*> slot_labels;
                slot_storage.reserve(slot_to_entry.size());
                slot_labels.reserve(slot_to_entry.size());
                for (int entry_idx : slot_to_entry) {
                    if (entry_idx >= 0 &&
                        entry_idx < static_cast<int>(entries.size())) {
                        slot_storage.push_back(entries[entry_idx].display_label);
                    } else {
                        slot_storage.emplace_back("(unknown)");
                    }
                    slot_labels.push_back(slot_storage.back().c_str());
                }
                std::vector<int> deleted_ids;
                bool clear_all = false;
                in.properties_panel->render_measurements(
                    *in.viewport, slot_labels, deleted_ids, clear_all);
                // Sync deletions back to the owning entries.
                if (clear_all) {
                    for (int entry_idx : slot_to_entry) {
                        if (entry_idx >= 0 &&
                            entry_idx < static_cast<int>(entries.size())) {
                            entries[entry_idx].measurements.clear();
                        }
                    }
                }
                for (int del_id : deleted_ids) {
                    for (auto& entry : entries) {
                        auto& ms = entry.measurements;
                        ms.erase(std::remove_if(ms.begin(), ms.end(),
                                                [del_id](const Measurement& m) {
                                                    return m.id == del_id;
                                                }),
                                 ms.end());
                    }
                }
            } else {
                ImGui::TextDisabled("Measurements panel unavailable.");
            }
            break;
        }
        case 5: // Histograms
        case 6: // Stacked Images
            render_stack(in, *current_panel == 5);
            break;
        default:
            break;
    }

    ImGui::End();
}

} // namespace idiff
