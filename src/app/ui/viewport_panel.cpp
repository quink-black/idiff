#include "app/ui/viewport_panel.h"

#include "app/app.h"          // ImageEntry, Measurement
#include "app/settings.h"     // AppSettings
#include "app/viewport.h"
#include "core/image.h"
#include "domain/diff_service.h"
#include "domain/selection_model.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace idiff {

void render_viewport_panel(const ViewportPanelInputs& in) {
    auto& entries = *in.entries;
    auto& selection = *in.selection;
    auto& diff_service = *in.diff_service;
    auto& settings = *in.settings;
    auto& slot_to_entry = *in.viewport_slot_to_entry;

    // Snapshot the diff service's dirty flag at the top of the frame:
    // diff_service.update() below clears it, but the measurement
    // reload path further down still needs to know whether the image
    // set or selection just changed.
    bool selection_changed = diff_service.is_dirty();

    // When the image set or selection changes, clear the viewport's
    // measurement display and reload from the new entries.  Measurements
    // are persisted per-entry and synced immediately on create/delete,
    // so no "save back" step is needed here.
    if (selection_changed && in.viewport) {
        in.viewport->clear_measurements();
    }

    // Upload dirty textures for selected images
    for (int s : selection.indices()) {
        if (s >= 0 && s < static_cast<int>(entries.size())) {
            if (entries[s].texture_dirty) {
                if (in.on_update_display_image) in.on_update_display_image(s);
            }
            if (in.on_upload_texture) in.on_upload_texture(s);
        }
    }

    if (in.on_update_source_tiles) in.on_update_source_tiles();

    {
        DiffService::Options opts;
        opts.amplification = *in.diff_amplification;
        opts.heatmap_color = *in.heatmap_color;
        opts.channel_mode = in.viewport->channel_view_mode();
        if (in.viewport->mode() == ComparisonMode::Reveal) {
            opts.mode = DiffService::Options::Mode::Reveal;
            opts.reveal = *in.reveal_options;
        }
        diff_service.update(entries, selection, opts, *in.status_text);
        diff_service.update_visible_tiles(
            entries, selection, opts, in.viewport->visible_regions(),
            static_cast<std::size_t>(settings.gpu_tile_cache_mib) *
                1024u * 1024u / kGpuTileCachePartitions);
    }

    // Build texture list from selected images. Place the reference
    // image first, followed by any additional selected images in their
    // natural order.
    std::vector<SDL_Texture*> tex_ptrs;
    std::vector<TextureTileView> texture_tiles;
    texture_tiles.reserve(selection.size());
    std::vector<int> tex_ws, tex_hs;
    std::vector<const char*> labels;
    // Hold label storage so const char* remains valid for the frame
    std::vector<std::string> label_storage;
    label_storage.reserve(selection.size());

    // Reset the slot->entry mapping; repopulated below in lockstep with the
    // vectors above so render_status_bar can map hovered slots back.
    slot_to_entry.clear();
    slot_to_entry.reserve(selection.size());

    int ref_idx = -1;
    if (in.get_ref_index) in.get_ref_index(ref_idx);

    auto push_entry = [&](int s, const char* prefix) {
        if (s < 0 || s >= static_cast<int>(entries.size())) return;
        const auto& e = entries[s];
        tex_ptrs.push_back(e.texture);
        texture_tiles.push_back({e.texture_tiles, e.tex_w, e.tex_h});
        // Report the source image's display dimensions (SAR-adjusted),
        // not the SDL texture size.  When two selected images differ in
        // resolution, update_display_image upscales the smaller one to
        // max(display_w, display_h) for pixel-aligned diffing, which
        // inflates entry.tex_w/tex_h.  Using those inflated values would
        // make rulers and measurements report sizes in the upscaled
        // coordinate system.  Display dimensions give the correct visual
        // size for aspect-ratio-correct rendering.
        //
        // Under lazy-load, selected entries have image resident after
        // upload_texture ran earlier in the frame; cached_info is the
        // fallback when decode failed (e.g. unreadable source) and the
        // entry has no pixels and no texture yet.
        int src_w = e.image_decoded && e.image
            ? e.image->info().display_width()
            : (e.cached_info.display_width()
               ? e.cached_info.display_width()
               : e.tex_w);
        int src_h = e.image_decoded && e.image
            ? e.image->info().display_height()
            : (e.cached_info.display_height()
               ? e.cached_info.display_height()
               : e.tex_h);
        tex_ws.push_back(src_w);
        tex_hs.push_back(src_h);
        // The slot index (the position of this cell in the viewport's
        // grid) is shown as a small bracketed prefix so the user has
        // a stable identifier they can quote when collaborating with
        // an AI agent over MCP -- "look at panel [1]" works without
        // ambiguity even when the underlying file path is long.
        const std::size_t slot_no = tex_ptrs.size() - 1;
        std::string lbl = prefix
            ? ("[" + std::to_string(slot_no) + "][" + prefix + "] " + e.display_label)
            : ("[" + std::to_string(slot_no) + "] " + e.display_label);
        label_storage.push_back(std::move(lbl));
        labels.push_back(label_storage.back().c_str());
        slot_to_entry.push_back(s);
    };

    if (ref_idx >= 0) push_entry(ref_idx, "Ref");
    for (int s : selection.indices()) {
        if (s == ref_idx) continue;
        push_entry(s, nullptr);
    }

    // Load saved measurements from the newly-mapped entries into the
    // viewport.  source_cell_index is rewritten to the current slot
    // position so the viewport can project the rectangles correctly.
    if (selection_changed && in.viewport) {
        auto& vp = *in.viewport;
        int max_id = 1;
        for (int slot = 0; slot < static_cast<int>(slot_to_entry.size()); slot++) {
            int entry_idx = slot_to_entry[slot];
            if (entry_idx >= 0 && entry_idx < static_cast<int>(entries.size())) {
                for (const auto& m : entries[entry_idx].measurements) {
                    Measurement copy = m;
                    copy.source_cell_index = slot;
                    vp.add_measurement(copy);
                }
                max_id = std::max(max_id, entries[entry_idx].next_measurement_id);
            }
        }
        vp.set_next_measurement_id(max_id);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
    if (!ImGui::Begin("Viewport", nullptr,
                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        in.viewport->cancel_overlay_drag();
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    auto& vp = *in.viewport;
    ImGuiIO& io = ImGui::GetIO();
    const bool window_hovered = ImGui::IsWindowHovered();
    const bool hovered = window_hovered && (vp.mode() != ComparisonMode::Overlay ||
        ImGui::IsMouseHoveringRect(vp.viewport_origin(), vp.viewport_origin() + vp.viewport_size()));
    bool focused = ImGui::IsWindowFocused();

    // --- Mouse wheel zoom with anchor at cursor position ---
    if (hovered) {
        float wheel = io.MouseWheel;
        if (wheel != 0.0f) {
            float factor = wheel > 0 ? 1.15f : (1.0f / 1.15f);
            float new_zoom = vp.zoom() * factor;
            vp.zoom_around(new_zoom, io.MousePos);
        }
    }

    // --- Middle-mouse drag to pan ---
    // Suppressed while a right-click selection rectangle is being drawn so
    // the two gestures never overlap.
    if (hovered && !vp.selecting() && !vp.overlay_slider_dragging() &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        ImVec2 delta = io.MouseDelta;
        vp.set_pan(vp.pan_x() + delta.x, vp.pan_y() + delta.y);
    }

    // --- Measurement drag (Measure mode, left button) ---
    // Mutually exclusive with pan and with selection-zoom.  The drag is
    // anchored on mouse-down at the cell under the cursor and that cell's
    // source-tex dimensions are frozen for the lifetime of the drag, so
    // dragging past the cell edge extrapolates in the source image's
    // coordinate system instead of re-resolving to another cell.
    //
    // Measure mode is a hold-to-activate hotkey: while M is held,
    // the next left-drag is captured as a measurement; releasing M
    // mid-drag does NOT abort, so the user can let go of the key
    // once dragging starts.  This is intentionally a bare letter --
    // App::frame() now keeps SDL_StopTextInput() in effect whenever
    // no ImGui InputText is focused, so the OS IME (Pinyin and the
    // like) never gets a chance to swallow M into a composition.
    // WantTextInput, not WantCaptureKeyboard, is the correct guard:
    // WantCaptureKeyboard is true whenever any ImGui window is
    // focused (including the viewport itself).
    bool measure_armed = !io.WantTextInput &&
                         ImGui::IsKeyDown(ImGuiKey_M);
    if (measure_armed != vp.measure_mode()) {
        vp.set_measure_mode(measure_armed);
        if (!measure_armed && !vp.measuring()) {
            vp.cancel_measurement();
        }
    }
    if (vp.measure_mode() || vp.measuring()) {
        bool click_left = hovered && !io.KeyCtrl &&
                          ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        // Clicking directly on an existing measurement's x button removes
        // it; do not also start a new drag from that click position.
        if (click_left && !vp.hover_measurement_close_hot() && !vp.selecting()) {
            vp.begin_measurement(io.MousePos);
        }
        if (vp.measuring()) {
            vp.update_measurement(io.MousePos);
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                const Measurement* committed = vp.end_measurement();
                // Sync the new measurement to its source entry so it
                // persists across selection changes.
                if (committed) {
                    int slot = committed->source_cell_index;
                    if (slot >= 0 && slot < static_cast<int>(slot_to_entry.size())) {
                        int entry_idx = slot_to_entry[slot];
                        if (entry_idx >= 0 && entry_idx < static_cast<int>(entries.size())) {
                            entries[entry_idx].measurements.push_back(*committed);
                            entries[entry_idx].next_measurement_id =
                                std::max(entries[entry_idx].next_measurement_id,
                                         committed->id + 1);
                        }
                    }
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                vp.cancel_measurement();
            }
        }
    }

    // --- Selection rectangle zoom (right-drag OR Ctrl+left-drag) ---
    // Ctrl+left-drag gives trackpad users a way to zoom-to-selection on
    // macOS where right-click drag is not naturally available.
    bool sel_start_right = ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hovered && !vp.overlay_slider_dragging();
    bool sel_start_ctrl  = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered && io.KeyCtrl;
    // --- Shift+left-click "quick pin" for the pixel inspector ---
    // Alt+Shift is reserved for snapped rotation.
    bool pin_requested = false;
    if (hovered && io.KeyShift && !io.KeyCtrl && !io.KeyAlt && !vp.measure_mode() &&
        !vp.measuring() && !vp.selecting() &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pin_requested = true;
    }
    // P key: pin the pixel under the cursor without leaving the
    // viewport.  Bare letter for one-handed use, made safe by the
    // app-wide SDL_StopTextInput discipline: while no InputText is
    // focused, the IME never sees the keystroke, so this never
    // pops a candidate window even with Pinyin active.  Guard with
    // !KeyCtrl/!KeyShift/!KeyAlt so future modifier combinations
    // (e.g. Shift+P) stay free, and only fire one pin per key-down.
    if (hovered && !io.WantTextInput && !io.KeyCtrl && !io.KeyShift &&
        !io.KeyAlt && !vp.measure_mode() && !vp.measuring() &&
        !vp.selecting() &&
        ImGui::IsKeyPressed(ImGuiKey_P, /*repeat=*/false)) {
        pin_requested = true;
    }
    if (hovered || vp.selecting()) {
        if (!vp.selecting() && (sel_start_right || sel_start_ctrl)) {
            vp.begin_selection(io.MousePos);
            *in.sel_drag_is_ctrl = sel_start_ctrl;
        }
        if (vp.selecting()) {
            vp.update_selection(io.MousePos);
            bool released = *in.sel_drag_is_ctrl
                ? ImGui::IsMouseReleased(ImGuiMouseButton_Left)
                : ImGui::IsMouseReleased(ImGuiMouseButton_Right);
            if (released) {
                ImVec2 smin = vp.selection_min();
                ImVec2 smax = vp.selection_max();
                float sw = smax.x - smin.x;
                float sh = smax.y - smin.y;
                if (sw > 8.0f && sh > 8.0f) {
                    vp.end_selection();  // commits zoom_to_rect
                } else {
                    vp.cancel_selection();  // too small, treat as click
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                vp.cancel_selection();
            }
        }
    }

    // --- Keyboard shortcuts (when viewport is focused) ---
    if ((focused || hovered) && !io.WantTextInput) {
        bool ctrl = io.KeyCtrl;
        // '0' or Ctrl+0 : fit to content
        if (ImGui::IsKeyPressed(ImGuiKey_0) || ImGui::IsKeyPressed(ImGuiKey_Keypad0)) {
            vp.fit_to_content();
        }
        // 'F' : fit to content
        if (ImGui::IsKeyPressed(ImGuiKey_F) && !ctrl) {
            vp.fit_to_content();
        }
        // Number keys for channel view are handled in the global shortcut
        // block above so they work even when the Viewport is not focused.
    }

    const bool pair = tex_ptrs.size() >= 2 && tex_ptrs[0] && tex_ptrs[1];
    // Toolbar
    {
        ComparisonMode mode = vp.mode();
        int mode_int = static_cast<int>(mode);
        ImGui::RadioButton("Split", &mode_int, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Overlay", &mode_int, 1);
        ImGui::SameLine();
        ImGui::RadioButton("Diff", &mode_int, 2);
        ImGui::SameLine();
        ImGui::RadioButton("Reveal", &mode_int, 3);
        if (static_cast<ComparisonMode>(mode_int) != mode) {
            vp.set_mode(static_cast<ComparisonMode>(mode_int));
            // Reveal slots are built by the diff service, so entering
            // or leaving that mode invalidates the cache.
            diff_service.mark_dirty();
            if (in.settings) in.settings->save();
        }

        // Grid layout selector (only meaningful in Split/Diff/Reveal modes)
        ComparisonMode current_mode = static_cast<ComparisonMode>(mode_int);
        if (current_mode == ComparisonMode::Split ||
            current_mode == ComparisonMode::Difference ||
            current_mode == ComparisonMode::Reveal) {
            ImGui::SameLine();
            ImGui::Spacing();
            ImGui::SameLine();
            ImGui::Text("Layout:");
            ImGui::SameLine();
            GridLayout gl = vp.grid_layout();
            int gl_int = static_cast<int>(gl);
            ImGui::PushItemWidth(70);
            if (ImGui::Combo("##layout", &gl_int, "Auto\0Row\0Col\0NxM\0")) {
                gl = static_cast<GridLayout>(gl_int);
                vp.set_grid_layout(gl);
                settings.grid_layout = gl_int;
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Grid layout: Auto (heuristic), Row (1xN), Col (Nx1), NxM (custom columns)");
            }

            if (gl == GridLayout::RowsCols) {
                ImGui::SameLine();
                int cols = vp.grid_cols();
                ImGui::PushItemWidth(40);
                if (ImGui::InputInt("C##grid_cols", &cols, 1, 1)) {
                    vp.set_grid_cols(cols);
                    settings.grid_cols = vp.grid_cols();
                    if (in.on_settings_changed) in.on_settings_changed();
                }
                ImGui::PopItemWidth();
            }
        }

        // Difference-mode options (heatmap color + amplification)
        if (current_mode == ComparisonMode::Difference) {
            ImGui::SameLine();
            ImGui::Spacing();
            ImGui::SameLine();
            ImGui::Text("Heatmap:");
            ImGui::SameLine();
            int hc_int = static_cast<int>(*in.heatmap_color);
            ImGui::PushItemWidth(70);
            if (ImGui::Combo("##heatmap_color", &hc_int, "Gray\0Inferno\0Viridis\0Coolwarm\0")) {
                *in.heatmap_color = static_cast<HeatmapColor>(hc_int);
                diff_service.mark_dirty();
                settings.heatmap_color = hc_int;
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Heatmap color scheme");
            }

            ImGui::SameLine();
            float amp = static_cast<float>(*in.diff_amplification);
            ImGui::PushItemWidth(60);
            if (ImGui::SliderFloat("Amp##diff_amp", &amp, 1.0f, 50.0f, "%.1fx")) {
                *in.diff_amplification = static_cast<double>(amp);
                diff_service.mark_dirty();
                settings.diff_amplification = *in.diff_amplification;
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Difference amplification factor");
            }
        }

        // Reveal-mode options: background radius, residual gain,
        // noise suppression, palette.
        if (current_mode == ComparisonMode::Reveal) {
            ImGui::SameLine();
            ImGui::Spacing();
            ImGui::SameLine();
            {
                // Channel first: chroma and Lab fields expose colour
                // structure that a luminance residual cancels out.
                const char* channels[] = {
                    "Luma", "Red", "Green", "Blue",
                    "Chroma R-G", "Chroma B-Y", "Lab a*", "Lab b*"};
                int channel = static_cast<int>(in.reveal_options->channel);
                ImGui::PushItemWidth(110);
                if (ImGui::Combo("##reveal_channel", &channel, channels,
                                 IM_ARRAYSIZE(channels))) {
                    in.reveal_options->channel =
                        static_cast<RevealChannel>(channel);
                    if (in.settings) settings.reveal_channel = channel;
                    diff_service.mark_dirty();
                    if (in.on_settings_changed) in.on_settings_changed();
                }
                ImGui::PopItemWidth();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Scalar field the residual is taken on. "
                                      "Chroma axes reveal colour banding that "
                                      "a luminance residual cancels out");
                }
            }
            ImGui::SameLine();
            ImGui::Text("Radius:");
            ImGui::SameLine();
            int radius = static_cast<int>(
                std::lround(in.reveal_options->background_sigma));
            ImGui::PushItemWidth(70);
            if (ImGui::SliderInt("##reveal_radius", &radius, 2, 200, "%d px")) {
                in.reveal_options->background_sigma = radius;
                if (in.settings) settings.reveal_radius = radius;
                diff_service.mark_dirty();
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Background estimate scale. Raise it "
                                  "until the whole watermark outline "
                                  "survives instead of only its edges");
            }

            ImGui::SameLine();
            float gain = static_cast<float>(in.reveal_options->amplification);
            ImGui::PushItemWidth(70);
            if (ImGui::SliderFloat("Gain##reveal_gain", &gain, 1.0f, 200.0f,
                                   "%.1fx")) {
                in.reveal_options->amplification = static_cast<double>(gain);
                if (in.settings) settings.reveal_gain = gain;
                diff_service.mark_dirty();
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Multiplier on the signed residual. "
                                  "Mid-gray means no deviation");
            }

            ImGui::SameLine();
            bool smooth = in.reveal_options->smooth;
            if (ImGui::Checkbox("Smooth", &smooth)) {
                in.reveal_options->smooth = smooth;
                if (in.settings) settings.reveal_smooth = smooth;
                diff_service.mark_dirty();
                if (in.on_settings_changed) in.on_settings_changed();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Suppress pixel grain before and after "
                                  "the background subtraction");
            }

            ImGui::SameLine();
            bool normalize = in.reveal_options->normalize;
            if (ImGui::Checkbox("Local##reveal_normalize", &normalize)) {
                in.reveal_options->normalize = normalize;
                if (in.settings) settings.reveal_normalize = normalize;
                diff_service.mark_dirty();
                if (in.on_settings_changed) in.on_settings_changed();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Divide the residual by a blurred local "
                                  "magnitude, so textured mid-tones and flat "
                                  "background share one gain. Without it a "
                                  "gain tuned for the background saturates "
                                  "clothing, hair and other textured areas");
            }

            if (in.reveal_options->normalize) {
                ImGui::SameLine();
                int nsigma = static_cast<int>(
                    std::lround(in.reveal_options->normalize_sigma));
                ImGui::PushItemWidth(70);
                if (ImGui::SliderInt("##reveal_nsigma", &nsigma, 10, 400,
                                     "%d px")) {
                    in.reveal_options->normalize_sigma = nsigma;
                    if (in.settings) settings.reveal_normalize_sigma = nsigma;
                    diff_service.mark_dirty();
                    if (in.on_settings_changed) in.on_settings_changed();
                }
                ImGui::PopItemWidth();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Local magnitude scale. Keep it well "
                                      "above the size of the structure being "
                                      "revealed");
                }
            }

            ImGui::SameLine();
            // Combo order: the two palettes that preserve the sign of
            // the residual first, then the sequential ones.  The index
            // mapping is separate from HeatmapColor's enum values.
            int palette = 0;
            switch (in.reveal_options->heatmap_color) {
                case HeatmapColor::Gray:     palette = 0; break;
                case HeatmapColor::Coolwarm: palette = 1; break;
                case HeatmapColor::Inferno:  palette = 2; break;
                case HeatmapColor::Viridis:  palette = 3; break;
            }
            ImGui::PushItemWidth(90);
            if (ImGui::Combo("##reveal_palette", &palette,
                             "Gray\0Coolwarm\0Inferno\0Viridis\0")) {
                HeatmapColor color = HeatmapColor::Gray;
                if (palette == 1) color = HeatmapColor::Coolwarm;
                else if (palette == 2) color = HeatmapColor::Inferno;
                else if (palette == 3) color = HeatmapColor::Viridis;
                in.reveal_options->heatmap_color = color;
                if (in.settings) {
                    settings.reveal_heatmap_color = static_cast<int>(color);
                }
                diff_service.mark_dirty();
                if (in.on_settings_changed) in.on_settings_changed();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Gray and Coolwarm keep the sign of the "
                                  "residual; Inferno and Viridis do not");
            }
        }

        ImGui::SameLine();
        ImGui::Spacing();
        ImGui::SameLine();

        float zoom = vp.zoom();
        if (ImGui::SmallButton("-")) {
            // Zoom out centered on viewport
            ImVec2 vp_center(vp.viewport_origin().x + vp.viewport_size().x * 0.5f,
                             vp.viewport_origin().y + vp.viewport_size().y * 0.5f);
            vp.zoom_around(zoom * 0.8f, vp_center);
        }
        ImGui::SameLine();
        ImGui::Text("%.0f%%", vp.zoom() * 100.0f);
        ImGui::SameLine();
        if (ImGui::SmallButton("+")) {
            ImVec2 vp_center(vp.viewport_origin().x + vp.viewport_size().x * 0.5f,
                             vp.viewport_origin().y + vp.viewport_size().y * 0.5f);
            vp.zoom_around(zoom * 1.25f, vp_center);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit")) {
            vp.fit_to_content();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("1:1")) {
            vp.zoom_to_actual();
        }

        ImGui::SameLine();
        ImGui::Spacing();
        ImGui::SameLine();
        bool can_save = !entries.empty() &&
                        (!selection.empty() ||
                         ((vp.mode() == ComparisonMode::Difference ||
                           vp.mode() == ComparisonMode::Reveal) &&
                          !diff_service.empty()));
        ImGui::BeginDisabled(!can_save);
        if (ImGui::SmallButton("Save...")) {
            if (in.on_save_viewport) in.on_save_viewport();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Save the current viewport (Split / Overlay / Diff) "
                              "to a PNG or JPEG file");
        }

        ImGui::SameLine();
        ImGui::Spacing();
        ImGui::SameLine();

        {
            bool ruler = vp.show_ruler();
            if (ImGui::Checkbox("Ruler", &ruler)) {
                vp.set_show_ruler(ruler);
                settings.show_ruler = ruler;
                if (in.on_settings_changed) in.on_settings_changed();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Show coordinate rulers along image edges");
            }
        }
        ImGui::SameLine();
        {
            bool grid = vp.show_grid();
            if (ImGui::Checkbox("Grid", &grid)) {
                vp.set_show_grid(grid);
                settings.show_grid = grid;
                if (in.on_settings_changed) in.on_settings_changed();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Show grid overlay on images");
            }
        }

        // --- Measurement mode ---
        // Measurement is a hold-to-activate gesture: hold M and left-drag
        // a region.  No persistent checkbox in the toolbar -- a sticky
        // toggle was too easy to leave on, causing stray clicks to draw
        // unwanted measurement rectangles.
        if (!vp.measurements().empty()) {
            ImGui::SameLine();
            ImGui::Spacing();
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear Measurements")) {
                vp.clear_measurements();
                // Also clear from the owning entries so they don't
                // reappear on the next selection change.
                for (int entry_idx : slot_to_entry) {
                    if (entry_idx >= 0 && entry_idx < static_cast<int>(entries.size())) {
                        entries[entry_idx].measurements.clear();
                    }
                }
            }
        if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Remove all saved measurements");
            }
        }

        int sel_count = static_cast<int>(selection.size());
        if (sel_count > 0) {
            ImGui::SameLine();
            ImGui::Spacing();
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.40f, 0.80f, 1.00f, 1.00f),
                               "%d images", sel_count);
        }

        ImGui::Separator();

        // Share the hint row so Free never pushes Save or Clear Measurements off screen.
        if (current_mode == ComparisonMode::Overlay) {
            auto state = vp.overlay();
            ImGui::BeginDisabled(!pair);
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("Horizontal").x + ImGui::GetFrameHeight() + 12);
            int orientation = static_cast<int>(state.orientation);
            if (ImGui::Combo("##orientation", &orientation, "Vertical\0Horizontal\0Free\0"))
                state.orient(static_cast<OverlayOrientation>(orientation));
            ImGui::SetItemTooltip("Drag the divider to move it. Alt+drag rotates; Alt+Shift snaps to 15 degrees.");
            if (state.orientation == OverlayOrientation::Free) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(86);
                ImGui::DragFloat("##angle", &state.angle, 0.25f, 0, 0, "%.2f deg");
                ImGui::SetItemTooltip("Clockwise from vertical. Drag or Ctrl+click to type degrees.");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Center")) state.position = 0.5f;
            ImGui::SetItemTooltip("Center without changing zoom or pan. Or double-click the divider.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Swap")) state.swapped = !state.swapped;
            ImGui::SetItemTooltip("Exchange the visible sides without changing the reference or selection.");
            ImGui::EndDisabled();
            vp.set_overlay(state);
            ImGui::SameLine();
        }

        // Hint about mouse interactions
        if (vp.measure_mode()) {
            ImGui::TextColored(ImVec4(0xFF/255.0f, 0xC8/255.0f, 0x32/255.0f, 1.00f),
                               "Measure (M held): left-drag a region | "
                               "Right-drag / Ctrl+drag: zoom to selection | "
                               "Hover a rect and click x to remove");
        } else if (current_mode == ComparisonMode::Overlay && pair) {
            ImGui::TextDisabled("Divider: drag to move | Alt+drag: rotate | +Shift: snap 15 deg | M: measure");
        } else {
            ImGui::TextColored(ImVec4(0.60f, 0.60f, 0.60f, 1.00f),
                               "Drag: pan | Right-drag / Ctrl+drag: zoom to selection | "
                               "Hold M + drag: measure region");
        }
    }

    // The toolbar has established the drawable area. Claim divider gestures
    // before pan or fit, but only after measurement and rectangle zoom.
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const bool inside = window_hovered && ImGui::IsMouseHoveringRect(origin, origin + size);
    if (vp.mode() == ComparisonMode::Overlay && pair)
        vp.update_overlay_drag(origin, size, inside);
    else
        vp.cancel_overlay_drag();
    if (!vp.overlay_slider_dragging() && !vp.measure_mode() && !vp.measuring() &&
        !vp.selecting() && (vp.mode() == ComparisonMode::Overlay ? inside : hovered)) {
        const auto start = io.MouseClickedPos[ImGuiMouseButton_Left];
        const bool from_canvas = start.x >= origin.x && start.x < origin.x + size.x &&
                                 start.y >= origin.y && start.y < origin.y + size.y;
        if (!io.KeyCtrl && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            (vp.mode() != ComparisonMode::Overlay || from_canvas)) {
            vp.set_pan(vp.pan_x() + io.MouseDelta.x, vp.pan_y() + io.MouseDelta.y);
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) vp.fit_to_content();
    }

    // Build diff texture/label vectors for Difference mode.  Each slot
    // is "A vs <partner>", in the same order DiffService::update()
    // populates the slot list, so metrics rows and viewport cells align.
    std::vector<SDL_Texture*> diff_tex_ptrs;
    std::vector<TextureTileView> diff_texture_tiles;
    diff_texture_tiles.reserve(diff_service.size());
    std::vector<int> diff_tex_ws, diff_tex_hs;
    std::vector<const char*> diff_labels;
    std::vector<std::string> diff_label_storage;
    diff_tex_ptrs.reserve(diff_service.size());
    diff_tex_ws.reserve(diff_service.size());
    diff_tex_hs.reserve(diff_service.size());
    diff_labels.reserve(diff_service.size());
    diff_label_storage.reserve(diff_service.size());
    {
        int ref_lbl_idx = -1;
        if (in.get_ref_index) in.get_ref_index(ref_lbl_idx);
        std::string ref_name = (ref_lbl_idx >= 0 &&
                                ref_lbl_idx < static_cast<int>(entries.size()))
                                    ? entries[ref_lbl_idx].display_label
                                    : std::string("Ref");
        for (const auto& slot : diff_service.slots()) {
            diff_tex_ptrs.push_back(slot.texture);
            diff_texture_tiles.push_back({slot.texture_tiles, slot.tex_w, slot.tex_h});
            diff_tex_ws.push_back(slot.tex_w);
            diff_tex_hs.push_back(slot.tex_h);
            std::string partner_name;
            if (slot.partner_entry_idx >= 0 &&
                slot.partner_entry_idx < static_cast<int>(entries.size())) {
                partner_name = entries[slot.partner_entry_idx].display_label;
            } else {
                partner_name = "?";
            }
            if (vp.mode() == ComparisonMode::Reveal) {
                // In reveal mode the slot points at the enhanced entry
                // itself; there is no A/partner pairing.  The reference
                // still leads the grid, so mark that cell.
                const bool is_ref = slot.partner_entry_idx == ref_lbl_idx;
                diff_label_storage.push_back(
                    is_ref ? "Reveal: [Ref] " + partner_name
                           : "Reveal: " + partner_name);
            } else {
                diff_label_storage.push_back("Diff: " + ref_name + " vs " +
                                             partner_name);
            }
            diff_labels.push_back(diff_label_storage.back().c_str());
        }
    }

    // Render viewport content
    vp.render(tex_ptrs, tex_ws, tex_hs, labels,
              diff_tex_ptrs, diff_tex_ws, diff_tex_hs, diff_labels,
              texture_tiles, diff_texture_tiles);
    // Pin the source under this frame's cursor, not the previous hover.
    if (pin_requested && in.on_shift_pin_click) in.on_shift_pin_click();

    // Detect channel view mode changes triggered inside the Viewport
    // combo and mark selected entries dirty so textures are re-uploaded
    // with the new channel extraction on the next frame.
    if (vp.channel_view_mode() != *in.last_channel_view_mode) {
        *in.last_channel_view_mode = vp.channel_view_mode();
        for (int s : selection.indices()) {
            if (s >= 0 && s < static_cast<int>(entries.size())) {
                entries[s].texture_dirty = true;
            }
        }
        // The diff must also recompute so the heatmap reflects the
        // newly-selected channel instead of all-RGB.
        diff_service.mark_dirty();
    }

    ImGui::End();
    ImGui::PopStyleVar();

    // Sync measurement deletions from the viewport (x button clicks
    // processed during draw_measurements) back to the owning entries.
    int deleted_id;
    while ((deleted_id = vp.consume_pending_delete()) >= 0) {
        for (auto& entry : entries) {
            auto& ms = entry.measurements;
            ms.erase(std::remove_if(ms.begin(), ms.end(),
                                    [deleted_id](const Measurement& m) {
                                        return m.id == deleted_id;
                                    }),
                     ms.end());
        }
    }
}

} // namespace idiff
