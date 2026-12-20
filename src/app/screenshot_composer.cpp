#include "app/screenshot_composer.h"

#include "app/viewport.h"
#include "domain/diff_service.h"
#include "core/image.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace idiff {

namespace {

// Convert any incoming Mat (8/16-bit, 1/3/4 channels, RGB(A) byte
// order) to BGRA-8.  Returns an empty Mat for unsupported channel
// counts.
cv::Mat to_bgra8(const cv::Mat& src) {
    cv::Mat s = src;
    if (s.depth() != CV_8U) {
        // Map [0, typeMax] -> [0, 255] so the saved image matches what
        // the user sees on screen (textures are uploaded 8-bit).
        double scale = (s.depth() == CV_16U) ? (1.0 / 257.0) : 1.0;
        s.convertTo(s, CV_8U, scale);
    }
    cv::Mat out;
    switch (s.channels()) {
        case 1: cv::cvtColor(s, out, cv::COLOR_GRAY2BGRA); break;
        // In-memory image mats are RGB/RGBA; convert to BGR/BGRA so
        // cv::imwrite produces a correct file.
        case 3: cv::cvtColor(s, out, cv::COLOR_RGB2BGRA); break;
        case 4: cv::cvtColor(s, out, cv::COLOR_RGBA2BGRA); break;
        default: return {};
    }
    return out;
}

void set_error(std::string* sink, const char* msg) {
    if (sink) *sink = msg;
}

// Restrict `src` to the window the viewport shows, expressed in
// normalized image coordinates.  Cropping keeps the export at the
// source resolution instead of resampling the on-screen pixels.
cv::Rect window_rect(cv::Size size, const Viewport::VisibleWindow& w) {
    const int x0 = std::clamp(int(std::floor(w.x0 * size.width)), 0, size.width - 1);
    const int y0 = std::clamp(int(std::floor(w.y0 * size.height)), 0, size.height - 1);
    const int x1 = std::clamp(int(std::ceil(w.x1 * size.width)), x0 + 1, size.width);
    const int y1 = std::clamp(int(std::ceil(w.y1 * size.height)), y0 + 1, size.height);
    return {x0, y0, x1 - x0, y1 - y0};
}

} // namespace

cv::Mat compose_viewport(const ComposeViewportInput& in,
                         std::string* error_message) {
    if (!in.entries || !in.selection) {
        set_error(error_message, "compose_viewport: entries/selection missing");
        return {};
    }
    const auto& entries = *in.entries;
    const auto& selection = *in.selection;

    auto entry_display_mat = [&](int idx) -> cv::Mat {
        if (idx < 0 || idx >= static_cast<int>(entries.size())) return {};
        const auto& e = entries[idx];
        const Image* img = e.display_image ? e.display_image.get()
                                           : e.image.get();
        if (!img) return {};
        return img->mat();
    };

    // Gather the ordered list of mats in the same order push_entry()
    // populates for the viewport (Ref first, then the remaining
    // selected entries in natural order).
    std::vector<cv::Mat> slot_mats;
    auto push_slot = [&](int idx) {
        cv::Mat m = entry_display_mat(idx);
        if (m.empty()) return;
        slot_mats.push_back(m);
    };
    if (in.ref_idx >= 0) push_slot(in.ref_idx);
    for (int s : selection) {
        if (s == in.ref_idx) continue;
        push_slot(s);
    }

    // A viewport whose mode matches the composed one tells us which part
    // of each slot the user is looking at.  Its layout is only valid for
    // the mode it last rendered, hence the mode equality check: the RPC
    // screenshot method can override `mode` without touching the GUI.
    auto slot_window = [&](int slot) -> std::optional<Viewport::VisibleWindow> {
        if (!in.viewport || in.viewport->mode() != in.mode) return std::nullopt;
        Viewport::VisibleWindow w;
        if (!in.viewport->visible_window(slot, w)) {
            return std::nullopt;
        }
        return w;
    };
    auto cropped = [&](const cv::Mat& m, int slot) -> cv::Mat {
        auto w = slot_window(slot);
        return w && !m.empty() ? m(window_rect(m.size(), *w)) : m;
    };
    if (in.mode != ComparisonMode::Overlay) {
        for (int i = 0; i < static_cast<int>(slot_mats.size()); i++) {
            slot_mats[i] = cropped(slot_mats[i], i);
        }
    }

    if (slot_mats.empty() &&
        !((in.mode == ComparisonMode::Difference ||
           in.mode == ComparisonMode::Reveal) &&
          in.diff && !in.diff->empty())) {
        set_error(error_message, "nothing to save (no media selected)");
        return {};
    }

    cv::Mat composed;

    if (in.mode == ComparisonMode::Difference ||
        in.mode == ComparisonMode::Reveal) {
        if (!in.diff || in.diff->empty()) {
            set_error(error_message,
                      in.mode == ComparisonMode::Reveal
                          ? "no reveal image available (select an image)"
                          : "no diff map available (select at least 2 media)");
            return {};
        }

        int n = static_cast<int>(in.diff->size());
        int cols = 1, rows = 1;
        Viewport::compute_grid(n, in.grid_layout, in.grid_cols, cols, rows);

        int cell_w = 0, cell_h = 0;
        for (int i = 0; i < n; i++) {
            if (!in.diff->slots()[i].image) continue;
            cv::Mat m = cropped(in.diff->slots()[i].image->mat(), i);
            cell_w = std::max(cell_w, m.cols);
            cell_h = std::max(cell_h, m.rows);
        }
        if (cell_w <= 0 || cell_h <= 0) {
            set_error(error_message, "diff image has zero dimensions");
            return {};
        }

        int out_w = cell_w * cols;
        int out_h = cell_h * rows;
        cv::Mat canvas = cv::Mat::zeros(out_h, out_w, CV_8UC4);

        for (int i = 0; i < n; i++) {
            if (!in.diff->slots()[i].image) continue;
            cv::Mat m = to_bgra8(cropped(in.diff->slots()[i].image->mat(), i));
            if (m.empty()) continue;
            int col = i % cols;
            int row = i / cols;
            int x = col * cell_w + (cell_w - m.cols) / 2;
            int y = row * cell_h + (cell_h - m.rows) / 2;
            m.copyTo(canvas(cv::Rect(x, y, m.cols, m.rows)));
        }

        cv::Scalar divider(255, 255, 255, 80);
        for (int c = 1; c < cols; c++) {
            cv::line(canvas, {c * cell_w, 0},
                     {c * cell_w, out_h - 1}, divider, 1);
        }
        for (int r = 1; r < rows; r++) {
            cv::line(canvas, {0, r * cell_h},
                     {out_w - 1, r * cell_h}, divider, 1);
        }
        composed = canvas;
    } else if (in.mode == ComparisonMode::Overlay) {
        if (slot_mats.size() == 1) {
            composed = to_bgra8(cropped(slot_mats[0], 0));
        } else {
            const cv::Size full(std::max(slot_mats[0].cols, slot_mats[1].cols),
                                std::max(slot_mats[0].rows, slot_mats[1].rows));
            const auto window = slot_window(0);
            const auto roi = window ? window_rect(full, *window) : cv::Rect({}, full);
            auto source = [&](int slot) {
                // Normally display_image is already on the common canvas.
                cv::Mat m = slot_mats[slot];
                if (m.size() != full) cv::resize(m, m, full);
                return to_bgra8(m(roi));
            };
            ImVec2 origin, size(float(full.width), float(full.height));
            ImVec2 lo, hi = size;
            if (window) {
                origin = in.viewport->viewport_origin();
                size = in.viewport->viewport_size();
                // Project the exact integer crop, including outward rounding.
                const ImVec2 scale(window->image_size.x / full.width, window->image_size.y / full.height);
                lo = window->image_pos + ImVec2(float(roi.x), float(roi.y)) * scale;
                hi = lo + ImVec2(float(roi.width), float(roi.height)) * scale;
            }
            const OverlayDivider line(origin, size, in.overlay);
            const auto region = line.clip(lo, hi, 1);
            // Rounding can extend the ROI past the viewport by a fraction
            // of a pixel. At either stop the hidden side must stay hidden.
            const bool at_stop = in.overlay.position == 0 || in.overlay.position == 1;
            composed = source(at_stop ? line.slot(line.center) : int(region.full));
            if (!at_stop && !region.full && region.count >= 3) {
                cv::Mat other = source(1);
                if (other.empty() || composed.empty()) {
                    set_error(error_message, "unsupported overlay image format");
                    return {};
                }
                auto pixel = [&](ImVec2 p) {
                    return cv::Point(int(std::round((p.x - lo.x) * roi.width / (hi.x - lo.x))),
                                     int(std::round((p.y - lo.y) * roi.height / (hi.y - lo.y))));
                };
                cv::Point points[5];
                for (int i = 0; i < region.count; ++i) points[i] = pixel(region.vertices[i].pos);
                cv::Mat mask = cv::Mat::zeros(roi.size(), CV_8U);
                cv::fillConvexPoly(mask, points, region.count, cv::Scalar(255));
                other.copyTo(composed, mask);
                ImVec2 start, end;
                if (line.segment(lo, hi, start, end))
                    cv::line(composed, pixel(start), pixel(end), cv::Scalar::all(255), 1);
            }
        }
    } else {  // Split
        int n = static_cast<int>(slot_mats.size());
        if (n == 0) {
            set_error(error_message, "no images to save");
            return {};
        }
        int cols = 1, rows = 1;
        Viewport::compute_grid(n, in.grid_layout, in.grid_cols, cols, rows);

        // Use the largest image size as the per-cell size so cells
        // stay uniform; smaller images are centered with transparent
        // padding.
        int cell_w = 0, cell_h = 0;
        for (const auto& m : slot_mats) {
            cell_w = std::max(cell_w, m.cols);
            cell_h = std::max(cell_h, m.rows);
        }
        if (cell_w <= 0 || cell_h <= 0) {
            set_error(error_message, "image has zero dimensions");
            return {};
        }

        int out_w = cell_w * cols;
        int out_h = cell_h * rows;
        cv::Mat canvas = cv::Mat::zeros(out_h, out_w, CV_8UC4);

        for (int i = 0; i < n; i++) {
            int col = i % cols;
            int row = i / cols;
            cv::Mat m = to_bgra8(slot_mats[i]);
            if (m.empty()) continue;
            int x = col * cell_w + (cell_w - m.cols) / 2;
            int y = row * cell_h + (cell_h - m.rows) / 2;
            m.copyTo(canvas(cv::Rect(x, y, m.cols, m.rows)));
        }

        cv::Scalar divider(255, 255, 255, 80);
        for (int c = 1; c < cols; c++) {
            cv::line(canvas, {c * cell_w, 0},
                     {c * cell_w, out_h - 1}, divider, 1);
        }
        for (int r = 1; r < rows; r++) {
            cv::line(canvas, {0, r * cell_h},
                     {out_w - 1, r * cell_h}, divider, 1);
        }
        composed = canvas;
    }

    if (composed.empty()) {
        set_error(error_message, "failed to compose viewport image");
        return {};
    }
    return composed;
}

} // namespace idiff
