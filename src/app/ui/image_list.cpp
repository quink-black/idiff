#include "app/ui/image_list.h"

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

void tag_filter(ImageTags& filter, const std::vector<ImageEntry>& entries) {
    if (entries.empty()) filter = {};
    if (ImGui::Button("Filter tags")) ImGui::OpenPopup("tag_filter");
    if (ImGui::BeginPopup("tag_filter")) {
        ImGui::TextDisabled("Match any selected tag");
        flag_controls(filter);
        auto choices = all_labels(entries);
        choices.insert(filter.labels.begin(), filter.labels.end());
        if (!choices.empty()) ImGui::TextDisabled("Text tags");
        label_controls(filter, choices);
        ImGui::EndPopup();
    }
    if (!filter.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Reset")) filter = {};
    }
}

void tag_summary(const ImageTags& tags) {
    ImGui::Indent();
    for (int i = 0; i < 5; ++i) {
        if (!tags.colors[i]) continue;
        color_dot(i);
        ImGui::SameLine(0, 2);
    }
    std::string text;
    for (int i = 0; i < 9; ++i)
        if (tags.numbers[i]) text += "[" + std::to_string(i + 1) + "] ";
    for (const auto& label : tags.labels) text += "#" + label + " ";
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::Unindent();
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

    if (!pairwise && selection.size() >= 2) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) {
            if (in.on_unselect_all) in.on_unselect_all();
        }
    }

    ImGui::Separator();

    tag_filter(*in.tag_filter, entries);
    if (!selection.empty()) {
        ImGui::TextColored(ImVec4(0.40f, 0.80f, 1.00f, 1.00f),
                           "%zu selected", selection.size());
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

            if (ImGui::SmallButton("Tags##edit")) ImGui::OpenPopup("edit_tags");
            if (ImGui::BeginPopup("edit_tags")) {
                tag_editor(entry.tags, in);
                ImGui::EndPopup();
            }
            ImGui::SameLine();

            // Selectable for the label -- also serves as drag source/target
            if (is_sel)
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.40f, 0.80f, 1.00f, 1.00f));
            ImGui::Selectable(entry.display_label.c_str(), is_sel,
                              ImGuiSelectableFlags_AllowOverlap);
            if (is_sel) ImGui::PopStyleColor();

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

            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", entry.path.c_str());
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

            if (i < static_cast<int>(entries.size()) && !entries[i].tags.empty())
                tag_summary(entries[i].tags);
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
