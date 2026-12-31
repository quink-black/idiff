#ifndef IDIFF_APP_UI_IMAGE_LIST_H
#define IDIFF_APP_UI_IMAGE_LIST_H

#include <functional>
#include <vector>

#include "domain/action_registry.h"
#include "domain/group_key.h"

namespace idiff {

class ComparisonConfigService;
class SelectionModel;
struct ImageEntry;

// Inputs to render_image_list.  Pointers are non-owning views; the
// host owns lifetime and must keep them alive across the call.
//
// The renderer writes through show_image_list when the panel closes,
// group_mode_ptr when the grouping changes, and last_clicked_index
// when setting the range anchor. Callbacks can reorder, add or remove
// entries and mark their textures dirty. Selection changes go through
// the controller rather than the read-only selection view.
struct ImageListInputs {
    std::vector<ImageEntry>* entries;
    const SelectionModel* selection;
    const ComparisonConfigService* comparison_config;

    // Buttons drawn above the list; null or empty hides the section.
    const std::vector<ActionButton>* actions = nullptr;
    std::function<void(int action_idx)> on_run_action;

    // Panel close button writes through this pointer.
    bool* show_image_list;

    // Grouping mode for the image list.  ByName groups entries
    // sharing the same filename stem; ByFolder groups entries in the
    // same parent directory; None disables grouping.  The combo
    // dropdown in the panel writes through this pointer.
    GroupMode* group_mode_ptr = nullptr;
    bool pairwise_mode = false;
    std::function<void(bool)> on_pairwise_mode_changed;

    // Current "anchor" for Shift+click range selection.  -1 means no
    // anchor.  Owned by App::State; the renderer updates it on click.
    int* last_clicked_index = nullptr;

    // Returns the entries-index currently used as the reference image
    // for overlay / diff (-1 when the selection is empty).  Provided
    // as a callback so the list does not duplicate the selection logic.
    std::function<void(int& ref_idx)> get_ref_index;

    // True when the entry at the given index wraps a YuvRawSource
    // and therefore supports the "Edit YUV parameters..." menu
    // item.  The renderer cannot dynamic_cast directly because
    // MediaSource is not exposed in this header.
    std::function<bool(int entry_idx)> entry_is_yuv;

    // Action callbacks.  All optional; missing callbacks make the
    // associated UI inert.
    std::function<void()> on_open_files;
    std::function<void(int group_idx)> on_switch_comparison_group;
    std::function<void(int from, int to)> on_move_entry;
    std::function<void(int entry_idx)> on_mark_as_reference;
    std::function<void()> on_select_all;
    std::function<void(int entry_idx)> on_select_only_this;
    std::function<void(int entry_idx)> on_select_group;
    std::function<void(int entry_idx)> on_click_entry;
    std::function<void()> on_invert_selection;
    std::function<void()> on_unselect_all;
    std::function<void(int from, int to)> on_select_range;
    std::function<void(int entry_idx)> on_reload_entry;
    std::function<void(int entry_idx)> on_duplicate_for_frame_compare;
    std::function<void()> on_reload_all;
    std::function<void(int entry_idx)> on_remove_entry;
    std::function<void()> on_remove_selected;
    std::function<void()> on_remove_all;
    std::function<void(int entry_idx)> on_edit_yuv_entry;

    // Invoked after any persistent setting changed (panel visibility)
    // so the host can save settings.
    std::function<void()> on_settings_changed;

    // Invoked after group_mode_ptr changes so the host can re-sort the
    // library and refresh the selection to match the new grouping.
    std::function<void()> on_group_mode_changed;
};

void render_image_list(const ImageListInputs& in);

} // namespace idiff

#endif // IDIFF_APP_UI_IMAGE_LIST_H
