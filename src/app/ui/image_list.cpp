#include "app/ui/image_list.h"
#include "app/ui/tag_badges.h"

#include "app/app.h"             // ImageEntry
#include "core/media_source.h"   // MediaSource::frame_count()
#include "domain/comparison_config_service.h"
#include "domain/group_key.h"
#include "domain/selection_model.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace idiff {

namespace {

struct TagColor {
    const char* name;
    ImU32 value;
};

constexpr TagColor palette[] = {
    {"Rose",   IM_COL32(194,  89, 105, 255)},
    {"Ochre",  IM_COL32(173, 124,  42, 255)},
    {"Teal",   IM_COL32( 38, 144, 119, 255)},
    {"Blue",   IM_COL32( 66, 129, 190, 255)},
    {"Violet", IM_COL32(149, 103, 189, 255)},
};

void color_dot(int i) {
    const float h = ImGui::GetTextLineHeight();
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h, h));
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(p.x + h / 2, p.y + h / 2), h * 0.39f, palette[i].value);
    ImGui::SetItemTooltip("%s", palette[i].name);
}

void flag_controls(ImageTags& tags) {
    ImGui::TextDisabled("Colors");
    for (int i = 0; i < 5; ++i) {
        color_dot(i);
        ImGui::SameLine();
        bool checked = tags.colors[i];
        if (ImGui::Checkbox(palette[i].name, &checked)) tags.colors.flip(i);
    }
    ImGui::TextDisabled("Numbers");
    for (int i = 0; i < 9; ++i) {
        if (i % 3) ImGui::SameLine();
        bool checked = tags.numbers[i];
        if (ImGui::Checkbox(std::to_string(i + 1).c_str(), &checked))
            tags.numbers.flip(i);
    }
}

void label_controls(ImageTags& tags, const std::set<std::string>& choices) {
    int id = 0;
    for (const auto& label : choices) {
        ImGui::PushID(id++);
        bool checked = tags.labels.count(label) != 0;
        if (ImGui::Checkbox("##label", &checked)) {
            if (checked) tags.labels.insert(label);
            else tags.labels.erase(label);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(label.c_str());
        ImGui::PopID();
    }
}

std::set<std::string> all_labels(const std::vector<ImageEntry>& entries) {
    std::set<std::string> result;
    for (const auto& entry : entries)
        result.insert(entry.tags.labels.begin(), entry.tags.labels.end());
    return result;
}

void tag_editor(ImageTags& tags, const ImageListInputs& in) {
    if (ImGui::IsWindowAppearing()) in.tag_input[0] = '\0';
    flag_controls(tags);
    ImGui::TextDisabled("Text tags");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    const bool enter = ImGui::InputTextWithHint("##tag", "New tag", in.tag_input,
        ImageListInputs::tag_capacity, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Add") || enter) {
        tags.add_label(in.tag_input);
        in.tag_input[0] = '\0';
    }
    label_controls(tags, all_labels(*in.entries));
    if (ImGui::Button("Clear tags")) tags = {};
}

void tag_toolbar(const ImageListInputs& in) {
    auto& filter = *in.tag_filter;
    const auto& entries = *in.entries;
    if (entries.empty()) filter = {};
    const auto& style = ImGui::GetStyle();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    auto button = [&](const char* label) {
        const float width = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right) ImGui::SameLine();
        return ImGui::Button(label);
    };
    ImGui::PushID("tag_toolbar");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Tags");
    if (button("Filters")) ImGui::OpenPopup("tag_filter");
    if (ImGui::BeginPopup("tag_filter")) {
        ImGui::TextDisabled("Match any selected tag");
        flag_controls(filter);
        auto choices = all_labels(entries);
        choices.insert(filter.labels.begin(), filter.labels.end());
        if (!choices.empty()) ImGui::TextDisabled("Text tags");
        label_controls(filter, choices);
        ImGui::EndPopup();
    }
    if (button(*in.compact_tags ? "Expand" : "Compact")) {
        *in.compact_tags = !*in.compact_tags;
        if (in.on_settings_changed) in.on_settings_changed();
    }
    if (button("Clear")) ImGui::OpenPopup("clear_tags");
    struct Action { const char* title; TagCategory category; };
    static constexpr Action actions[] = {
        {"Clear All Numeric", TagCategory::Numeric}, {"Clear All Colors", TagCategory::Colors},
        {"Clear All Texts", TagCategory::Texts}, {"Clear All", TagCategory::All},
    };
    const char* requested = nullptr;
    if (ImGui::BeginPopup("clear_tags")) {
        for (const auto& action : actions)
            if (ImGui::MenuItem(action.title)) requested = action.title;
        ImGui::EndPopup();
    }
    if (requested) ImGui::OpenPopup(requested);
    for (const auto& action : actions) {
        if (!ImGui::BeginPopupModal(action.title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) continue;
        ImGui::TextUnformatted("Clear these tags from all loaded media,\nincluding hidden rows and all config groups?");
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button("Clear")) {
            if (in.on_clear_tags) in.on_clear_tags(action.category);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!filter.empty() && button("Reset")) filter = {};
    ImGui::PopID();
}

// Draw over the row's single Selectable. Badges never become focus or drag targets.
// A null draw list measures the wrapped height before submitting the Selectable.
float layout_row(const ImageEntry& entry, bool compact, ImVec2 start, float width, ImDrawList* draw) {
    const auto& tags = entry.tags;
    const float h = ImGui::GetTextLineHeight();
    const float gap = 2.0f;
    if (!draw && (compact || tags.empty())) return h;
    const auto* name = entry.display_label.c_str();
    const float pad = h * 0.3f;
    auto pill_width = [&](const char* text) { return ImGui::CalcTextSize(text).x + pad * 2; };
    float right = start.x + width;
    ImVec2 p = start;
    bool overflow = false;
    float name_width = draw ? std::min(width, ImGui::CalcTextSize(name).x) : 0;
    if (compact && !tags.empty()) {
        // Fit all badges before clipping any. Reserve a readable filename and
        // a visible overflow marker when even the shortened name won't fit.
        float needed = tags.colors.count() * (h + gap);
        for (int i = 1; i <= 9; ++i)
            if (tags.numbers[i - 1]) needed += pill_width(std::to_string(i).c_str()) + gap;
        for (const auto& label : tags.labels) needed += pill_width(label.c_str()) + gap;
        const float minimum = std::min(name_width, width * 0.45f);
        overflow = minimum + needed > width;
        if (overflow) right -= std::min(h, width * 0.3f);
        name_width = std::max(minimum, std::min(name_width, width - needed));
    }
    const char* tip = nullptr;
    auto place = [&](float w) {
        if (p.x + w <= right) return true;
        if (compact) { overflow = true; return false; }
        p = ImVec2(start.x, p.y + h + gap);
        return true;
    };
    auto colors = [&]() {
        for (int i = 0; i < 5; ++i) {
            if (!tags.colors[i]) continue;
            if (compact && p.x + h + gap + name_width > right) break;
            if (!place(h)) break;
            if (draw) {
                draw->AddCircleFilled(ImVec2(p.x + h / 2, p.y + h / 2), h * 0.39f, palette[i].value);
                if (ImGui::IsMouseHoveringRect(p, ImVec2(p.x + h, p.y + h))) tip = palette[i].name;
            }
            p.x += h + gap;
        }
    };
    if (compact) colors();
    if (draw) {
        draw->PushClipRect(p, ImVec2(p.x + name_width, p.y + h), true);
        draw->AddText(p, ImGui::GetColorU32(ImGuiCol_Text), name);
        draw->PopClipRect();
        p.x += name_width + gap;
    }
    if (!compact && !tags.empty()) {
        p = ImVec2(start.x, start.y + h + gap);
        colors();
    }
    auto pill = [&](const char* label, ImU32 color) {
        const float natural = pill_width(label);
        float w = std::min(width, natural);
        if (compact && right - p.x >= h * 1.5f) w = std::min(w, right - p.x);
        if (!place(w)) return;
        if (draw) {
            draw->AddRectFilled(p, ImVec2(p.x + w, p.y + h), color, h / 2);
            draw->PushClipRect(p, ImVec2(p.x + w - pad / 2, p.y + h), true);
            draw->AddText(ImVec2(p.x + pad, p.y), IM_COL32(24, 28, 36, 255), label);
            draw->PopClipRect();
        }
        if (w < natural) overflow = true;
        p.x += w + gap;
    };
    for (int i = 1; i <= 9; ++i)
        if (tags.numbers[i - 1]) pill(std::to_string(i).c_str(), number_badge_color(i));
    for (const auto& label : tags.labels) pill(label.c_str(), text_badge_color(label));
    if (compact && overflow) draw->AddText(ImVec2(right, start.y), ImGui::GetColorU32(ImGuiCol_Text), "+");
    if (draw && ImGui::IsItemHovered()) {
        if (tip) ImGui::SetTooltip("%s", tip);
        else if (ImGui::BeginTooltip()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
            ImGui::TextUnformatted(name);
            ImGui::TextUnformatted(entry.path.c_str());
            if (overflow) {
                for (int i = 0; i < 5; ++i) if (tags.colors[i]) ImGui::TextUnformatted(palette[i].name);
                for (int i = 0; i < 9; ++i) if (tags.numbers[i]) ImGui::Text("%d", i + 1);
                for (const auto& label : tags.labels) ImGui::TextUnformatted(label.c_str());
            }
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    return p.y - start.y + h;
}

} // namespace

void render_image_list(const ImageListInputs& in) {
    auto& entries = *in.entries;
    auto& selection = *in.selection;
    bool pairwise = in.pairwise_mode;

    // Track whether the panel close button was clicked so we can
    // persist the change.
    bool was_visible = in.show_image_list ? *in.show_image_list : true;

    ImGui::SetNextWindowSize(ImVec2(220, 400), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Media List", in.show_image_list)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("+ Add Media", ImVec2(-1, 0))) {
        if (in.on_open_files) in.on_open_files();
    }

    // Group mode combo -- directly in the panel for easy access.
    if (in.group_mode_ptr) {
        const char* preview;
        switch (*in.group_mode_ptr) {
            case GroupMode::None:    preview = "No Grouping"; break;
            case GroupMode::ByName:  preview = "Group by Name"; break;
            case GroupMode::ByFolder: preview = "Group by Folder"; break;
            default:                  preview = "No Grouping"; break;
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##group_mode", preview)) {
            if (ImGui::Selectable("No Grouping",
                    *in.group_mode_ptr == GroupMode::None)) {
                *in.group_mode_ptr = GroupMode::None;
                if (in.on_group_mode_changed) in.on_group_mode_changed();
            }
            if (*in.group_mode_ptr == GroupMode::None)
                ImGui::SetItemDefaultFocus();
            if (ImGui::Selectable("Group by Name",
                    *in.group_mode_ptr == GroupMode::ByName)) {
                *in.group_mode_ptr = GroupMode::ByName;
                if (in.on_group_mode_changed) in.on_group_mode_changed();
            }
            if (*in.group_mode_ptr == GroupMode::ByName)
                ImGui::SetItemDefaultFocus();
            if (ImGui::Selectable("Group by Folder",
                    *in.group_mode_ptr == GroupMode::ByFolder)) {
                *in.group_mode_ptr = GroupMode::ByFolder;
                if (in.on_group_mode_changed) in.on_group_mode_changed();
            }
            if (*in.group_mode_ptr == GroupMode::ByFolder)
                ImGui::SetItemDefaultFocus();
            ImGui::EndCombo();
        }
    }

    if (ImGui::Checkbox("Pairwise mode", &pairwise) && in.on_pairwise_mode_changed) {
        in.on_pairwise_mode_changed(pairwise);
    }
    ImGui::SetItemTooltip("Keep the reference image selected and compare it against one candidate at a time.");

    // Group selector, only shown when a comparison-config is active.
    // Switching the combo triggers an on-demand download + load of the
    // selected group; only that one group's pixels are kept resident.
    if (in.comparison_config &&
        in.comparison_config->current_index() >= 0 &&
        in.comparison_config->has_config()) {
        const auto& groups = in.comparison_config->config().groups;
        int idx = in.comparison_config->current_index();
        std::string preview = (idx >= 0 &&
                               idx < static_cast<int>(groups.size()))
            ? groups[idx].name : std::string("(none)");
        preview += " (" +
            std::to_string((idx >= 0 && idx < static_cast<int>(groups.size()))
                           ? groups[idx].items.size() : 0) + ")";
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##group", preview.c_str())) {
            for (int i = 0; i < static_cast<int>(groups.size()); ++i) {
                std::string label = groups[i].name + "  (" +
                    std::to_string(groups[i].items.size()) + ")";
                bool selected = (i == idx);
                if (ImGui::Selectable(label.c_str(), selected)) {
                    if (in.on_switch_comparison_group) {
                        in.on_switch_comparison_group(i);
                    }
                }
                if (!groups[i].description.empty() &&
                    ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", groups[i].description.c_str());
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("Group %d / %d",
                            idx + 1, static_cast<int>(groups.size()));
        const int prev_idx =
            in.comparison_config->step_target(GroupStep::Previous);
        const int next_idx =
            in.comparison_config->step_target(GroupStep::Next);
        ImGui::SameLine();
        ImGui::BeginDisabled(prev_idx < 0);
        if (ImGui::SmallButton("Prev") && in.on_switch_comparison_group) {
            in.on_switch_comparison_group(prev_idx);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Previous group ([)");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(next_idx < 0);
        if (ImGui::SmallButton("Next") && in.on_switch_comparison_group) {
            in.on_switch_comparison_group(next_idx);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Next group (])");
        }
    }

    if (in.actions && !in.actions->empty()) {
        ImGui::Separator();
        const auto& style = ImGui::GetStyle();
        const float line_right =
            ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (std::size_t i = 0; i < in.actions->size(); ++i) {
            const ActionButton& b = (*in.actions)[i];
            const float width = ImGui::CalcTextSize(b.label.c_str()).x +
                                style.FramePadding.x * 2.0f;
            if (i > 0 && ImGui::GetItemRectMax().x + style.ItemSpacing.x +
                             width <= line_right) {
                ImGui::SameLine();
            }
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Button(b.label.c_str()) && in.on_run_action) {
                in.on_run_action(static_cast<int>(i));
            }
            if (ImGui::IsItemHovered()) {
                std::string tip = b.command.front();
                for (std::size_t k = 1; k < b.command.size(); ++k) {
                    tip += ' ' + b.command[k];
                }
                if (!b.key_text.empty()) tip += "\nKey: " + b.key_text;
                ImGui::SetTooltip("%s", tip.c_str());
            }
            ImGui::PopID();
        }
    }

    ImGui::Separator();
    tag_toolbar(in);
    int target = -1;
    if (pairwise && in.pairwise_target && in.on_click_entry &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
        if (ImGui::Shortcut(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat)) target = in.pairwise_target(1);
        if (ImGui::Shortcut(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat)) target = in.pairwise_target(-1);
        if (target >= 0) {
            in.on_click_entry(target);
            if (in.last_clicked_index) *in.last_clicked_index = target;
        }
    }
    if (!selection.empty()) {
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::Text("%zu selected", selection.size());
        if (!pairwise && selection.size() >= 2) {
            const auto& style = ImGui::GetStyle();
            if (ImGui::GetItemRectSize().x + style.ItemSpacing.x + ImGui::CalcTextSize("Unselect").x +
                    2 * style.FramePadding.x <= width) ImGui::SameLine();
            if (ImGui::SmallButton("Unselect") && in.on_unselect_all) in.on_unselect_all();
        }
    }

    // Duplicating for frame comparison appends to `entries`.  It must
    // not run while the row loop iterates that vector: group_keys was
    // sized before the loop, so an extra row would read past its end,
    // and removal callbacks shrink `entries` mid-loop.  Record the click
    // and apply it after the list has finished rendering.
    int pending_duplicate_index = -1;

    float list_height = ImGui::GetContentRegionAvail().y;
    if (ImGui::BeginChild("##image_list_child", ImVec2(0, list_height), false)) {
        int ref_idx = -1;
        if (in.get_ref_index) in.get_ref_index(ref_idx);

        const bool group_mode = in.group_mode_ptr &&
                                *in.group_mode_ptr != GroupMode::None;

        // Pre-compute group keys so group boundaries can be drawn
        // without recomputing keys on every iteration.
        std::vector<std::string> group_keys;
        if (group_mode) {
            group_keys.reserve(entries.size());
            if (in.comparison_config && in.comparison_config->has_config()) {
                // Config mode: every resident entry belongs to the
                // loaded comparison group (matching
                // AppController::group_indices), so one shared key --
                // no separators inside the group.
                for (std::size_t k = 0; k < entries.size(); ++k) {
                    group_keys.emplace_back("config");
                }
            } else {
                for (const auto& e : entries) {
                    switch (*in.group_mode_ptr) {
                        case GroupMode::ByFolder:
                            group_keys.push_back(
                                group_key_from_directory(e.path));
                            break;
                        case GroupMode::ByName:
                        default:
                            group_keys.push_back(
                                group_key_from_filename(e.filename));
                            break;
                    }
                }
            }
        }

        int previous = -1;
        int group_color_idx = 0;  // alternates at each group boundary

        for (int i = 0; i < static_cast<int>(entries.size()); i++) {
            auto& entry = entries[i];
            if (!entry.tags.matches(*in.tag_filter)) continue;
            ImGui::PushID(i);

            // Group-mode visual indicators: separator between groups
            // and alternating row tint.
            if (group_mode) {
                if (previous >= 0 && group_keys[i] != group_keys[previous]) {
                    ImGui::Separator();
                    ++group_color_idx;
                }
                // Subtle background tint for alternating groups.
                if (group_color_idx % 2 == 1) {
                    ImVec2 p_min = ImGui::GetCursorScreenPos();
                    float row_h = ImGui::GetTextLineHeightWithSpacing();
                    ImVec2 p_max(p_min.x + ImGui::GetContentRegionAvail().x,
                                 p_min.y + row_h);
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->AddRectFilled(p_min, p_max,
                        ImGui::GetColorU32(ImGuiCol_Text, 0.06f));
                }
            }

            previous = i;
            bool is_sel = selection.contains(i);
            const char* ref_tag = (i == ref_idx) ? "Ref" : nullptr;

            bool checked = is_sel;
            if (ImGui::Checkbox("##sel", &checked) && in.on_click_entry) {
                in.on_click_entry(i);
            }

            ImGui::SameLine();

            // Draw the Ref tag as a pill in front of the label so the
            // user can tell which selected entry feeds overlay / diff
            // as the reference image.
            if (ref_tag) {
                ImVec4 pill_col = ImVec4(0.30f, 0.70f, 1.00f, 1.00f);
                ImGui::PushStyleColor(ImGuiCol_Button, pill_col);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pill_col);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, pill_col);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
                ImGui::SmallButton(ref_tag);
                ImGui::PopStyleColor(4);
                ImGui::SameLine();
            }

            const auto start = ImGui::GetCursorScreenPos();
            const float width = std::max(ImGui::GetTextLineHeight(), ImGui::GetContentRegionAvail().x);
            const float row_height = layout_row(entry, *in.compact_tags, start, width, nullptr);
            ImGui::Selectable("##media", is_sel, ImGuiSelectableFlags_None, ImVec2(width, row_height));
            auto* draw = ImGui::GetWindowDrawList();
            if (i == target) {
                if (start.y < draw->GetClipRectMin().y || row_height > ImGui::GetWindowHeight())
                    ImGui::SetScrollHereY(0);
                else if (start.y + row_height > draw->GetClipRectMax().y)
                    ImGui::SetScrollHereY(1);
            }
            if (ImGui::IsItemVisible()) layout_row(entry, *in.compact_tags, start, width, draw);

            // Shift+click on the Selectable triggers range selection.
            // Plain click toggles the entry (or group) and updates the
            // anchor for future Shift+clicks.
            if (ImGui::IsItemHovered() &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                ImGuiIO& io = ImGui::GetIO();
                if (io.KeyShift && in.last_clicked_index &&
                    *in.last_clicked_index >= 0 &&
                    *in.last_clicked_index != i &&
                    in.on_select_range) {
                    in.on_select_range(*in.last_clicked_index, i);
                } else if (in.on_click_entry) {
                    in.on_click_entry(i);
                    if (in.last_clicked_index) *in.last_clicked_index = i;
                }
            }

            // Drag source
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                ImGui::SetDragDropPayload("IMAGE_REORDER", &i, sizeof(int));
                ImGui::Text("%s", entry.display_label.c_str());
                ImGui::EndDragDropSource();
            }

            // Drop target
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("IMAGE_REORDER")) {
                    int src = *static_cast<const int*>(payload->Data);
                    if (in.on_move_entry) in.on_move_entry(src, i);
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginPopupContextItem("entry_ctx")) {
                if (ImGui::BeginMenu("Tags")) {
                    tag_editor(entry.tags, in);
                    ImGui::EndMenu();
                }
                const bool local = entry.has_local_source();
                ImGui::BeginDisabled(!local);
                if (ImGui::MenuItem("Show in File Explorer") && in.on_reveal_file) in.on_reveal_file(i);
                if (!local && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Requires an original local file, not a cached URL");
                if (ImGui::MenuItem("Save As...") && in.on_save_as) in.on_save_as(i);
                if (!local && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Requires an original local file, not a cached URL");
                ImGui::EndDisabled();
                // Only YUV streams can have their decoder parameters
                // re-edited after load; other sources (still images)
                // don't have user-visible parameters.
                if (in.entry_is_yuv && in.entry_is_yuv(i)) {
                    if (ImGui::MenuItem("Edit YUV parameters...")) {
                        if (in.on_edit_yuv_entry) in.on_edit_yuv_entry(i);
                    }
                    ImGui::Separator();
                }
                // Selection operations
                if (!pairwise && !entries.empty()) {
                    if (ImGui::MenuItem("Select All")) {
                        if (in.on_select_all) in.on_select_all();
                    }
                }
                if (!pairwise && ImGui::MenuItem("Select Only This")) {
                    if (in.on_select_only_this) in.on_select_only_this(i);
                }
                if (in.group_mode_ptr &&
                    *in.group_mode_ptr != GroupMode::None &&
                    in.on_select_group) {
                    if (ImGui::MenuItem("Select Group")) {
                        in.on_select_group(i);
                    }
                }
                bool already_ref = (i == ref_idx && selection.has_explicit_reference());
                if (ImGui::MenuItem("Mark as Reference", nullptr, false,
                                    !already_ref)) {
                    if (in.on_mark_as_reference) in.on_mark_as_reference(i);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip(
                        "Use this media as the reference for overlay / diff.");
                }
                if (!pairwise && !entries.empty() && selection.size() < entries.size()) {
                    if (ImGui::MenuItem("Invert Selection")) {
                        if (in.on_invert_selection) in.on_invert_selection();
                    }
                }
                if (!pairwise && !selection.empty()) {
                    if (ImGui::MenuItem("Unselect All")) {
                        if (in.on_unselect_all) in.on_unselect_all();
                    }
                }
                if ((!pairwise || i == ref_idx) && in.on_duplicate_for_frame_compare &&
                    entry.source && entry.source->frame_count() > 1) {
                    if (ImGui::MenuItem("Duplicate for Frame Compare")) {
                        pending_duplicate_index = i;
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip(
                            "Add a second entry for this file, offset by\n"
                            "one frame, and select both so adjacent\n"
                            "frames can be compared.");
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Reload", "F5")) {
                    if (in.on_reload_entry) in.on_reload_entry(i);
                }
                if (entries.size() > 1) {
                    if (ImGui::MenuItem("Reload All")) {
                        if (in.on_reload_all) in.on_reload_all();
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Remove")) {
                    if (in.on_remove_entry) in.on_remove_entry(i);
                }
                if (selection.size() >= 2) {
                    char sel_label[64];
                    std::snprintf(sel_label, sizeof(sel_label),
                                  "Remove Selected (%zu)", selection.size());
                    if (ImGui::MenuItem(sel_label)) {
                        if (in.on_remove_selected) in.on_remove_selected();
                    }
                }
                if (!entries.empty()) {
                    if (ImGui::MenuItem("Remove All")) {
                        if (in.on_remove_all) in.on_remove_all();
                    }
                }
                ImGui::EndPopup();
            }

            ImGui::PopID();
        }
        if (previous < 0 && !in.tag_filter->empty())
            ImGui::TextDisabled("No matching media");
    }
    ImGui::EndChild();

    if (pending_duplicate_index >= 0 && in.on_duplicate_for_frame_compare) {
        in.on_duplicate_for_frame_compare(pending_duplicate_index);
    }

    if (entries.empty()) {
        ImGui::TextDisabled("No media loaded.");
        ImGui::TextDisabled("Ctrl+O or click '+' to add.");
    }

    ImGui::End();

    // Persist panel visibility if the close button was clicked.
    if (in.show_image_list && *in.show_image_list != was_visible) {
        if (in.on_settings_changed) in.on_settings_changed();
    }
}

} // namespace idiff
