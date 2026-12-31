// Phase 1 JSON-RPC method handlers.
//
// Each method is a closure registered against the dispatcher.
// The closures capture `this` (App*) so they can reach App's private
// members directly -- defining them as a member function of App
// (App::register_rpc_methods) keeps that access path explicit.
//
//   state.get             () -> { entries: [...], selection: [...],
//                                 reference: int|null, pairwise_mode: bool, view: {...} }
//   library.load          (paths: [string]) -> { added: int }
//   library.duplicate     (entry, frame_offset?: int) -> { index: int,
//                                                          total: int }
//   library.set_reference (index: int | path: string) -> {}
//   library.remove        (index: int | path: string) -> {}
//   selection.set         (indices: [int] | entries: [int|string]) -> {}
//   view.set_mode         (mode: "split"|"overlay"|"difference",
//                          slider?: float) -> {}
//   view.set_pairwise_mode(enabled: bool) -> {}
//   view.set_group_by_name(enabled: bool) -> {}
//   view.screenshot       (path: string,
//                          slider?: float,
//                          mode?: "split"|"overlay"|"difference")
//                            -> { path: string, width: int, height: int }
//   metrics.compare       (ref?: entry, targets?: [entry])
//                            -> { ref: {...}, results: [...] }
//   pixel.sample          (x: int, y: int, entries?: [entry])
//                            -> { x, y, samples: [...] }
//
// All handlers run on the main (GUI) thread because that is where
// rpc_server_->drain() is called from frame() -- so they may freely
// mutate App / Controller / SDL state without locks.
//
// Entry addressing: methods that act on one entry take either its
// `index` or its `path`; a path shared by several entries is rejected
// (see rpc_params.h).
//
// Validation: anything that would have been an UI-time error (bad
// index, unknown mode string, missing required field) is reported as
// an InvalidParams (-32602) RpcException.  Anything that is well-
// formed but failed for state reasons (e.g. screenshot composer
// returns empty Mat because nothing is selected) is also surfaced as
// InvalidParams; we reserve InternalError for I/O failures we did not
// expect (encode failure, file write failure).

#include "app/app.h"

#ifdef IDIFF_HAVE_RPC

#include "app/controller.h"
#include "app/rpc_params.h"
#include "app/rpc_queries.h"
#include "app/rpc/rpc_dispatcher.h"
#include "app/rpc/socket_paths.h"
#include "app/screenshot_composer.h"
#include "app/viewport.h"
#include "core/channel_view.h"
#include "core/detail/platform_utf8.h"
#include "core/image.h"
#include "core/image_loader.h"
#include "core/media_source.h"
#include "domain/comparison_config_service.h"
#include "domain/diff_service.h"
#include "domain/image_library.h"
#include "domain/selection_model.h"
#include "domain/timeline_model.h"

#include <nlohmann/json.hpp>

#include <opencv2/imgcodecs.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace idiff {

using nlohmann::json;
using rpc::ErrorCode;
using rpc::RpcException;
using rpc_params::check_index;
using rpc_params::require_entry_field;
using rpc_params::require_int_field;
using rpc_params::require_object;
using rpc_params::require_string_field;
using rpc_params::resolve_entries;
using rpc_params::resolve_entry;

namespace {

bool require_enabled(const json& params) {
    require_object(params);
    auto it = params.find("enabled");
    if (it == params.end() || !it->is_boolean()) {
        throw RpcException(ErrorCode::InvalidParams,
            "missing or non-boolean field: enabled");
    }
    return it->get<bool>();
}

ComparisonMode parse_mode(const std::string& s) {
    if (s == "split")      return ComparisonMode::Split;
    if (s == "overlay")    return ComparisonMode::Overlay;
    if (s == "difference") return ComparisonMode::Difference;
    if (s == "reveal")     return ComparisonMode::Reveal;
    throw RpcException(ErrorCode::InvalidParams,
        "mode must be one of: split, overlay, difference, reveal (got \""
        + s + "\")");
}

const char* mode_to_string(ComparisonMode m) {
    switch (m) {
        case ComparisonMode::Split:      return "split";
        case ComparisonMode::Overlay:    return "overlay";
        case ComparisonMode::Difference: return "difference";
        case ComparisonMode::Reveal:     return "reveal";
    }
    return "split";
}

const char* heatmap_color_to_string(HeatmapColor c) {
    switch (c) {
        case HeatmapColor::Gray:     return "gray";
        case HeatmapColor::Inferno:  return "inferno";
        case HeatmapColor::Viridis:  return "viridis";
        case HeatmapColor::Coolwarm: return "coolwarm";
    }
    return "gray";
}

HeatmapColor parse_heatmap_color(const std::string& s) {
    if (s == "gray")     return HeatmapColor::Gray;
    if (s == "inferno")  return HeatmapColor::Inferno;
    if (s == "viridis")  return HeatmapColor::Viridis;
    if (s == "coolwarm") return HeatmapColor::Coolwarm;
    throw RpcException(ErrorCode::InvalidParams,
        "palette must be one of: gray, inferno, viridis, coolwarm (got \""
        + s + "\")");
}

const char* reveal_channel_to_string(RevealChannel c) {
    switch (c) {
        case RevealChannel::Luma:     return "luma";
        case RevealChannel::Red:      return "red";
        case RevealChannel::Green:    return "green";
        case RevealChannel::Blue:     return "blue";
        case RevealChannel::ChromaRG: return "chroma_rg";
        case RevealChannel::ChromaBY: return "chroma_by";
        case RevealChannel::LabA:     return "lab_a";
        case RevealChannel::LabB:     return "lab_b";
    }
    return "luma";
}

RevealChannel parse_reveal_channel(const std::string& s) {
    if (s == "luma")      return RevealChannel::Luma;
    if (s == "red")       return RevealChannel::Red;
    if (s == "green")     return RevealChannel::Green;
    if (s == "blue")      return RevealChannel::Blue;
    if (s == "chroma_rg") return RevealChannel::ChromaRG;
    if (s == "chroma_by") return RevealChannel::ChromaBY;
    if (s == "lab_a")     return RevealChannel::LabA;
    if (s == "lab_b")     return RevealChannel::LabB;
    throw RpcException(ErrorCode::InvalidParams,
        "channel must be one of: luma, red, green, blue, chroma_rg, "
        "chroma_by, lab_a, lab_b (got \"" + s + "\")");
}

const char* group_mode_to_string(GroupMode m) {
    switch (m) {
        case GroupMode::None:    return "none";
        case GroupMode::ByName:  return "by_name";
        case GroupMode::ByFolder: return "by_folder";
    }
    return "none";
}

GroupMode parse_group_mode(const std::string& s) {
    if (s == "none")     return GroupMode::None;
    if (s == "by_name")  return GroupMode::ByName;
    if (s == "by_folder") return GroupMode::ByFolder;
    throw RpcException(ErrorCode::InvalidParams,
        "group_mode must be one of: none, by_name, by_folder (got \""
        + s + "\")");
}

} // namespace


void App::register_rpc_methods() {
    if (!rpc_dispatcher_) return;
    auto& d = *rpc_dispatcher_;

    // --- app.identity ----------------------------------------------
    //
    // Single round-trip the MCP server uses to confirm that the
    // socket path it just connected to actually belongs to an idiff
    // (rather than some unrelated UDS server that happens to live in
    // /tmp/idiff-*).  Also lets a multi-instance UI tell the user
    // which window the agent is talking to.
    d.register_method("app.identity",
        [this](const json& /*params*/) -> json {
            return json{
                {"name",   "idiff"},
                {"pid",    rpc_pid()},
                {"socket", rpc_socket_path()},
                {"label",  rpc_identity()},
            };
        });

    // --- app.list_instances ----------------------------------------
    //
    // Re-runs the /tmp/idiff-*.sock sweep on demand and reports back
    // one entry per probe.  Stale entries (ECONNREFUSED) are cleaned
    // up as a side effect of the sweep, mirroring what init() does.
    // Used by the MCP server when its own discovery turns up more
    // than one live instance: returning the list lets the agent
    // show the user a chooser without poking the filesystem itself.
    d.register_method("app.list_instances",
        [this](const json& /*params*/) -> json {
            auto probes = rpc::sweep_stale_sockets();
            json arr = json::array();
            for (const auto& p : probes) {
                json je = {
                    {"path",    p.path},
                    {"pid",     p.pid},
                    {"alive",   p.alive},
                    {"removed", p.removed},
                };
                if (p.alive && p.pid > 0) {
                    je["label"] = rpc::compose_identity_label(p.pid);
                }
                if (p.alive && p.pid == rpc_pid()) {
                    je["self"] = true;
                }
                arr.push_back(std::move(je));
            }
            return json{
                {"self_pid",    rpc_pid()},
                {"self_socket", rpc_socket_path()},
                {"self_label",  rpc_identity()},
                {"instances",   std::move(arr)},
            };
        });

    // --- state.get -------------------------------------------------
    //
    // Returns a snapshot of everything an external client needs to
    // understand the current session: image list, selection, explicit
    // reference (if any), viewport mode + slider, image dimensions.
    // No params.
    d.register_method("state.get",
        [this](const json& /*params*/) -> json {
            json entries_json = json::array();
            const auto& entries = entries_view();
            for (std::size_t i = 0; i < entries.size(); ++i) {
                const auto& e = entries[i];
                json je;
                je["index"]    = static_cast<int>(i);
                je["path"]     = e.path;
                je["filename"] = e.filename;
                je["label"]    = e.display_label;
                if (e.image) {
                    const auto& info = e.image->info();
                    je["width"]  = info.width;
                    je["height"] = info.height;
                } else {
                    je["width"]  = 0;
                    je["height"] = 0;
                }
                je["frames"] = e.source ? e.source->frame_count() : 1;
                je["frame_offset"] = e.frame_offset;
                je["cached_frame"] = e.cached_frame;
                entries_json.push_back(std::move(je));
            }

            json selection_json = json::array();
            for (int s : selection_->indices()) selection_json.push_back(s);

            int ref_idx = -1;
            controller_->get_ref_index(ref_idx);

            Viewport& vp = rpc_viewport();
            json view = {
                {"mode",   mode_to_string(vp.mode())},
                {"slider", vp.overlay_slider_pos()},
                {"zoom",   vp.zoom()},
                {"pan_x",  vp.pan_x()},
                {"pan_y",  vp.pan_y()},
                {"channel_view", channel_view_mode_label(vp.channel_view_mode())},
                {"reveal", json{
                    {"radius", std::lround(
                        rpc_reveal_options().background_sigma)},
                    {"gain", rpc_reveal_options().amplification},
                    {"smooth", rpc_reveal_options().smooth},
                    {"channel", reveal_channel_to_string(
                        rpc_reveal_options().channel)},
                    {"normalize", rpc_reveal_options().normalize},
                    {"normalize_sigma",
                        rpc_reveal_options().normalize_sigma},
                    {"palette", heatmap_color_to_string(
                        rpc_reveal_options().heatmap_color)},
                }},
            };

            // Timeline state: current frame, total frames across all
            // multi-frame entries, and the playback rate adopted from
            // the active source.
            json timeline = {
                {"current_frame", timeline_->current_frame()},
                {"total_frames",  TimelineModel::length(entries)},
                {"fps",           timeline_->playback_fps()},
            };

            // Per-comparison references: expose the mapping the AI
            // / user populated via library.set_comparison_reference,
            // plus the key of the currently-active comparison so
            // callers can correlate the entries above with their
            // comparison.
            json crefs = json::object();
            for (const auto& [k, v] : controller_->comparison_references()) {
                crefs[k] = v;
            }
            std::string current_key;
            if (!selection_->indices().empty()) {
                current_key = controller_->comparison_key_of(
                    *selection_->indices().begin());
            }

            return json{
                {"identity", json{
                    {"name",   "idiff"},
                    {"pid",    rpc_pid()},
                    {"socket", rpc_socket_path()},
                    {"label",  rpc_identity()},
                }},
                {"entries",   std::move(entries_json)},
                {"selection", std::move(selection_json)},
                {"reference", ref_idx < 0 ? json(nullptr) : json(ref_idx)},
                {"explicit_reference",
                    selection_->has_explicit_reference()},
                {"group_mode", group_mode_to_string(rpc_group_mode())},
                {"group_by_name", rpc_group_by_name()},
                {"pairwise_mode", controller_->pairwise_mode()},
                {"view",      std::move(view)},
                {"timeline",  std::move(timeline)},
                {"comparison_references", std::move(crefs)},
                {"current_comparison_key",
                    current_key.empty() ? json(nullptr) : json(current_key)},
            };
        });

    // --- library.load ---------------------------------------------
    //
    // Same code path as the GUI's File > Open: routes through
    // App::load_paths() so JSON comparison configs are auto-detected
    // and YUV files queue the parameter dialog (which we deliberately
    // keep -- raw YUV needs metadata, and silently rejecting it would
    // surprise the user more than a dialog popping up).
    d.register_method("library.load",
        [this](const json& params) -> json {
            require_object(params);
            auto it = params.find("paths");
            if (it == params.end() || !it->is_array()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "missing or non-array field: paths");
            }
            std::vector<std::string> paths;
            paths.reserve(it->size());
            for (const auto& p : *it) {
                if (!p.is_string()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "paths[] must contain strings only");
                }
                paths.push_back(p.get<std::string>());
            }

            const std::size_t before = entries_view().size();
            load_paths(paths);
            const std::size_t after  = entries_view().size();

            return json{
                {"added", static_cast<int>(after - before)},
                {"total", static_cast<int>(after)},
            };
        });

    // --- library.duplicate -----------------------------------------
    //
    // Append a second entry that opens the same file, shifted by
    // frame_offset on the shared timeline.  Selecting the original and
    // the duplicate together compares two frames of one multi-frame
    // source (e.g. frame N against frame N+1 of a single GIF).
    // The returned integer index is the reliable way to address the
    // new entry: both entries now share one path, and path-based
    // lookup rejects ambiguous matches (see rpc_params.h).
    d.register_method("library.duplicate",
        [this](const json& params) -> json {
            require_object(params);
            int idx = require_entry_field(params, entries_view());
            int offset = 0;
            auto it = params.find("frame_offset");
            if (it != params.end()) {
                if (!it->is_number_integer()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "frame_offset must be an integer");
                }
                offset = it->get<int>();
            }
            std::string reason;
            const int new_idx =
                controller_->duplicate_entry(idx, offset, &reason);
            if (new_idx < 0) {
                throw RpcException(ErrorCode::InvalidParams,
                    reason.empty() ? "entry cannot be duplicated" : reason);
            }
            return json{
                {"index", new_idx},
                {"total", static_cast<int>(entries_view().size())},
            };
        });

    // --- library.set_reference -------------------------------------
    //
    // Pin a specific entry as the "A" side of all comparisons.
    // Routes through the controller so the same selection bookkeeping
    // (insert into selection if missing, mark diff dirty) the GUI
    // right-click does also fires here.
    d.register_method("library.set_reference",
        [this](const json& params) -> json {
            require_object(params);
            int idx = require_entry_field(params, entries_view());
            controller_->mark_as_reference(idx);
            return json::object();
        });

    // --- library.list_comparisons ----------------------------------
    //
    // A "comparison" is the set of images shown together when the
    // user picks one in the Group-by-Name image list (or the items
    // of the active comparison-config group).  This is the
    // horizontal axis -- which images appear on screen at once.
    // The vertical axis (which entry plays the reference role)
    // lives in library.set_comparison_reference and is owned by the
    // caller's rule.
    //
    // When a comparison config is active, returns one entry per
    // config group (only the resident comparison has its `entries`
    // populated; other comparisons list the key only so the caller
    // can still pin a reference for them via
    // library.set_comparison_reference).  Otherwise returns one
    // entry per filename-stem comparison.
    d.register_method("library.list_comparisons",
        [this](const json& /*params*/) -> json {
            const auto& entries = entries_view();
            const auto& crefs = controller_->comparison_references();
            json arr = json::array();
            for (const auto& c : controller_->list_comparisons()) {
                json entries_json = json::array();
                std::string ref_path;
                auto it = crefs.find(c.key);
                if (it != crefs.end()) ref_path = it->second;
                for (int idx : c.entries) {
                    if (idx < 0 || idx >= static_cast<int>(entries.size())) {
                        continue;
                    }
                    const auto& e = entries[idx];
                    // Extract the directory portion so AI-side rules
                    // can match on it without re-parsing path.
                    std::string directory;
                    auto sep = e.path.find_last_of("/\\");
                    if (sep != std::string::npos) {
                        directory = e.path.substr(0, sep);
                    }
                    json je = {
                        {"index",        idx},
                        {"path",         e.path},
                        {"filename",     e.filename},
                        {"directory",    std::move(directory)},
                        {"is_reference", !ref_path.empty()
                                          && e.path == ref_path},
                    };
                    entries_json.push_back(std::move(je));
                }
                json je = {
                    {"key",       c.key},
                    {"name",      c.name},
                    {"current",   c.current},
                    {"entries",   std::move(entries_json)},
                };
                if (!ref_path.empty()) je["reference_path"] = ref_path;
                arr.push_back(std::move(je));
            }
            return arr;
        });

    // --- library.set_comparison_reference --------------------------
    //
    // Pin `path` as the reference for the comparison identified by
    // `key`.  Comparison keys come from
    // library.list_comparisons[].key.  The path is not validated
    // against the current library (the comparison may not be
    // resident); the mapping is applied lazily on the next
    // comparison switch.  Pass an empty path to clear the mapping
    // for `key`.
    d.register_method("library.set_comparison_reference",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& key = require_string_field(params, "key");
            // path is required but may be empty (means "clear").
            auto pit = params.find("path");
            if (pit == params.end() || !pit->is_string()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "missing or non-string field: path");
            }
            const std::string& path = pit->get_ref<const std::string&>();
            if (key.empty()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "key must be non-empty");
            }
            controller_->set_comparison_reference(key, path);
            return json::object();
        });

    // --- library.remove --------------------------------------------
    //
    // Drops an entry and patches the selection.  Goes through
    // App::remove_entry so the file watcher is unsubscribed and any
    // pending reload-dialog notification for that path is cleared.
    d.register_method("library.remove",
        [this](const json& params) -> json {
            require_object(params);
            int idx = require_entry_field(params, entries_view());
            remove_entry(idx);
            return json::object();
        });

    // --- selection.set ---------------------------------------------
    //
    // Wholesale replace the selection.  Empty array clears it.  Takes
    // exactly one of `indices` (integers) or `entries` (index or path
    // per element).  Every element is resolved up front so the caller
    // gets one clean error rather than a partially-applied selection.
    d.register_method("selection.set",
        [this](const json& params) -> json {
            require_object(params);
            auto it = params.find("indices");
            auto eit = params.find("entries");
            if ((it == params.end()) == (eit == params.end())) {
                throw RpcException(ErrorCode::InvalidParams,
                    "pass exactly one of: indices, entries");
            }
            std::set<int> new_sel;
            if (eit != params.end()) {
                for (int idx : resolve_entries(*eit, entries_view(), "entries"))
                    new_sel.insert(idx);
            } else {
                if (!it->is_array()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "indices must be an array");
                }
                const std::size_t n = entries_view().size();
                for (const auto& v : *it) {
                    if (!v.is_number_integer()) {
                        throw RpcException(ErrorCode::InvalidParams,
                            "indices[] must contain integers only");
                    }
                    int idx = v.get<int>();
                    check_index(idx, n, "indices[i]");
                    new_sel.insert(idx);
                }
            }

            // Honor the grouping invariant the GUI enforces via
            // AppController::click_in_group: when grouping is on (any
            // mode other than None), a selection must live in exactly
            // one comparison.  The GUI physically cannot produce a
            // cross-comparison selection; a raw selection.set could,
            // leaving the viewport diffing unrelated images.  Reject
            // it (rather than silently narrowing) so the caller learns
            // the selection was wrong instead of wondering why images
            // disappeared.  The anchor is the smallest index, matching
            // the reference-image rule.
            if (rpc_group_mode() != GroupMode::None &&
                new_sel.size() >= 2) {
                int anchor = *new_sel.begin();
                std::string anchor_key = controller_->comparison_key_of(anchor);
                if (!anchor_key.empty()) {
                    for (int idx : new_sel) {
                        std::string k = controller_->comparison_key_of(idx);
                        if (!k.empty() && k != anchor_key) {
                            throw RpcException(ErrorCode::InvalidParams,
                                "selection spans multiple comparisons while "
                                "group-by-name is on: index " +
                                std::to_string(idx) + " (" + k +
                                ") does not match index " +
                                std::to_string(anchor) + " (" + anchor_key +
                                "); select within one comparison or turn "
                                "group-by-name off via view.set_group_by_name");
                        }
                    }
                }
            }

            // Replacing the selection invalidates the diff cache; the
            // controller's mark_as_reference path does that for us, but
            // a bare replace() does not.
            if (selection_->replace(std::move(new_sel))) {
                diff_service_->mark_dirty();
                // Resolve the group's reference before pairwise mode
                // trims a bulk selection to two entries.
                controller_->apply_comparison_reference();
                controller_->on_selection_changed();
            }
            return json::object();
        });

    // --- view.set_mode ---------------------------------------------
    //
    // mode is mandatory, slider only meaningful in overlay mode and
    // is silently ignored for other modes (kept as state but not
    // visible until the user switches to overlay).
    d.register_method("view.set_mode",
        [this](const json& params) -> json {
            require_object(params);
            ComparisonMode m = parse_mode(require_string_field(params, "mode"));
            Viewport& vp = rpc_viewport();
            vp.set_mode(m);
            // The reveal slots (and only those) depend on the mode, so
            // a mode switch must invalidate the diff cache.
            diff_service_->mark_dirty();

            auto it = params.find("slider");
            if (it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "slider must be a number in [0,1]");
                }
                vp.set_overlay_slider_pos(it->get<float>());
            }
            return json::object();
        });

    // --- view.set_pairwise_mode ------------------------------------
    d.register_method("view.set_pairwise_mode",
        [this](const json& params) -> json {
            controller_->set_pairwise_mode(require_enabled(params));
            save_settings();
            return json::object();
        });

    // --- view.set_group_mode ---------------------------------------
    //
    // Set the image-list grouping mode -- the same enum the GUI combo
    // drives.  "none" disables grouping, "by_name" groups by filename
    // stem, "by_folder" groups by parent directory.  The setting is
    // persisted, matching the GUI combo path; changing the mode does
    // not change the current selection, only how future selections
    // are validated.
    d.register_method("view.set_group_mode",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& s = require_string_field(params, "mode");
            rpc_set_group_mode(parse_group_mode(s));
            return json::object();
        });

    // --- view.set_group_by_name ------------------------------------
    //
    // Deprecated alias for view.set_group_mode.  Kept so old RPC
    // clients keep working; maps true -> by_name, false -> none.
    d.register_method("view.set_group_by_name",
        [this](const json& params) -> json {
            rpc_set_group_by_name(require_enabled(params));
            return json::object();
        });

    // --- view.screenshot -------------------------------------------
    //
    // Composes whatever the viewport is currently showing into a
    // single image and writes it to `path`.  Optional slider/mode let
    // the caller momentarily override the GUI state for this snapshot
    // without the user seeing a flicker -- the override is local to
    // the composer call (we don't mutate the viewport for it).
    d.register_method("view.screenshot",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& path = require_string_field(params, "path");

            Viewport& vp = rpc_viewport();
            ComparisonMode mode = vp.mode();
            float slider = vp.overlay_slider_pos();

            if (auto it = params.find("mode"); it != params.end()) {
                if (!it->is_string()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "mode must be a string");
                }
                mode = parse_mode(it->get<std::string>());
            }
            if (auto it = params.find("slider"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "slider must be a number in [0,1]");
                }
                slider = std::clamp(it->get<float>(), 0.0f, 1.0f);
            }

            int ref_idx = -1;
            controller_->get_ref_index(ref_idx);

            // The composer reads the diff cache directly, while the
            // cache is normally rebuilt during rendering.  A client
            // that switches mode and captures in one burst can reach
            // this point before the next frame, so when the cached
            // slot kind does not match the requested view -- or a
            // previous call already invalidated it -- rebuild now
            // instead of capturing another mode's slots.
            const bool cache_is_reveal =
                vp.mode() == ComparisonMode::Reveal;
            const bool want_reveal = mode == ComparisonMode::Reveal;
            if (diff_service_->is_dirty() ||
                cache_is_reveal != want_reveal) {
                rpc_refresh_diff(want_reveal);
                // The cache now describes the requested snapshot, not
                // the live viewport.  Mark before composing so a
                // failure below cannot strand it in the other kind.
                if (mode != vp.mode()) diff_service_->mark_dirty();
            }

            ComposeViewportInput in;
            in.mode = mode;
            in.ref_idx = ref_idx;
            in.selection = &selection_->indices();
            in.entries = &entries_view();
            in.diff = diff_service_;
            in.overlay_slider_pos = slider;
            in.grid_layout = vp.grid_layout();
            in.grid_cols = vp.grid_cols();
            in.viewport = &vp;

            std::string err;
            cv::Mat composed = compose_viewport(in, &err);
            if (composed.empty()) {
                throw RpcException(ErrorCode::InvalidParams,
                                   "screenshot: " + err);
            }

            // Pick the encoder from the file extension; default to PNG
            // when none was given.  Match save_viewport_dialog's flow.
            auto dot = path.rfind('.');
            std::string ext = (dot != std::string::npos) ? path.substr(dot)
                                                         : ".png";
            std::vector<std::uint8_t> buf;
            if (!cv::imencode(ext, composed, buf)) {
                throw RpcException(ErrorCode::InternalError,
                    "screenshot: failed to encode " + ext + " image");
            }
            std::string final_path = path;
            if (dot == std::string::npos) final_path += ".png";
            if (!platform::write_file_binary(final_path, buf.data(),
                                             buf.size())) {
                throw RpcException(ErrorCode::InternalError,
                    "screenshot: failed to write file: " + final_path);
            }


            return json{
                {"path",   final_path},
                {"width",  composed.cols},
                {"height", composed.rows},
                {"bytes",  static_cast<int>(buf.size())},
            };
        });

    // --- view.set_zoom_pan ------------------------------------------
    //
    // Set zoom and/or pan directly.  All parameters are optional;
    // only the provided fields are applied.
    d.register_method("view.set_zoom_pan",
        [this](const json& params) -> json {
            require_object(params);
            Viewport& vp = rpc_viewport();

            if (auto it = params.find("zoom"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "zoom must be a number");
                }
                vp.set_zoom(static_cast<float>(it->get<double>()));
            }
            if (auto it = params.find("pan_x"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "pan_x must be a number");
                }
                vp.set_pan(static_cast<float>(it->get<double>()), vp.pan_y());
            }
            if (auto it = params.find("pan_y"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "pan_y must be a number");
                }
                vp.set_pan(vp.pan_x(), static_cast<float>(it->get<double>()));
            }
            return json::object();
        });

    // --- view.set_channel -------------------------------------------
    //
    // Switch the single-channel view mode.  Accepts short names
    // (r/g/b/a/y/u/v/none/rgb).
    d.register_method("view.set_channel",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& ch = require_string_field(params, "channel");
            ChannelViewMode m;
            if (ch == "r")        m = ChannelViewMode::R;
            else if (ch == "g")   m = ChannelViewMode::G;
            else if (ch == "b")   m = ChannelViewMode::B;
            else if (ch == "a")   m = ChannelViewMode::AlphaGray;
            else if (ch == "y")   m = ChannelViewMode::Y;
            else if (ch == "u")   m = ChannelViewMode::U;
            else if (ch == "v")   m = ChannelViewMode::V;
            else if (ch == "none") m = ChannelViewMode::None;
            else if (ch == "rgb") m = ChannelViewMode::RGB;
            else {
                throw RpcException(ErrorCode::InvalidParams,
                    "channel must be one of: r, g, b, a, y, u, v, "
                    "none, rgb (got \"" + ch + "\")");
            }
            rpc_viewport().set_channel_view_mode(m);
            return json::object();
        });

    // --- view.set_reveal -------------------------------------------
    //
    // Tune the single-image reveal view.  Every field is optional;
    // the call only invalidates the reveal cache, so a caller can set
    // radius and gain in one round-trip before taking a screenshot.
    d.register_method("view.set_reveal",
        [this](const json& params) -> json {
            require_object(params);
            RevealOptions& ro = rpc_reveal_options();

            if (auto it = params.find("radius"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "radius must be a number in [1, 1000]");
                }
                const double v = it->get<double>();
                if (!(v >= 1.0 && v <= 1000.0)) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "radius must be in [1, 1000]");
                }
                ro.background_sigma = v;
            }
            if (auto it = params.find("gain"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "gain must be a number in [0.1, 1000]");
                }
                const double v = it->get<double>();
                if (!(v >= 0.1 && v <= 1000.0)) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "gain must be in [0.1, 1000]");
                }
                ro.amplification = v;
            }
            if (auto it = params.find("smooth"); it != params.end()) {
                if (!it->is_boolean()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "smooth must be a boolean");
                }
                ro.smooth = it->get<bool>();
            }
            if (auto it = params.find("channel"); it != params.end()) {
                if (!it->is_string()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "channel must be a string");
                }
                ro.channel = parse_reveal_channel(it->get<std::string>());
            }
            if (auto it = params.find("normalize"); it != params.end()) {
                if (!it->is_boolean()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "normalize must be a boolean");
                }
                ro.normalize = it->get<bool>();
            }
            if (auto it = params.find("normalize_sigma"); it != params.end()) {
                if (!it->is_number()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "normalize_sigma must be a number in [1, 1000]");
                }
                const double v = it->get<double>();
                if (!(v >= 1.0 && v <= 1000.0)) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "normalize_sigma must be in [1, 1000]");
                }
                ro.normalize_sigma = v;
            }
            if (auto it = params.find("palette"); it != params.end()) {
                if (!it->is_string()) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "palette must be a string");
                }
                ro.heatmap_color =
                    parse_heatmap_color(it->get<std::string>());
            }

            diff_service_->mark_dirty();
            return json::object();
        });

    // --- selection.select_group -------------------------------------
    //
    // Return the group selection after any pairwise trimming.
    d.register_method("selection.select_group",
        [this](const json& params) -> json {
            require_object(params);
            int idx = require_entry_field(params, entries_view());
            bool changed = controller_->select_group(idx);
            json indices = json::array();
            for (int s : selection_->indices()) indices.push_back(s);
            return json{{"changed", changed}, {"indices", std::move(indices)}};
        });

    // --- selection.select_range -------------------------------------
    //
    // Pairwise mode treats the endpoint as a click instead of a range.
    d.register_method("selection.select_range",
        [this](const json& params) -> json {
            require_object(params);
            int from = require_int_field(params, "from");
            int to   = require_int_field(params, "to");
            check_index(from, entries_view().size(), "from");
            check_index(to,   entries_view().size(), "to");
            bool changed = controller_->select_range(from, to);
            json indices = json::array();
            for (int s : selection_->indices()) indices.push_back(s);
            return json{{"changed", changed}, {"indices", std::move(indices)}};
        });

    // --- comparison_config.load -------------------------------------
    //
    // Load a JSON comparison config file, replacing the current
    // session.  Routes through App::load_comparison_config_from_path
    // (not the controller directly) so the same side effects the GUI
    // relies on -- file-watcher registration and the first-load switch
    // to Overlay mode -- also fire for the RPC channel.
    d.register_method("comparison_config.load",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& path = require_string_field(params, "path");
            load_comparison_config_from_path(path);
            return json{
                {"entries",       static_cast<int>(entries_view().size())},
                {"groups",
                    static_cast<int>(comparison_config_->group_count())},
                {"current_group", comparison_config_->current_index()},
            };
        });

    // --- comparison_config.switch_group -----------------------------
    //
    // Switch to the given comparison config group index.  Routes
    // through App::switch_to_comparison_group for the same reason as
    // comparison_config.load above.  current_group reflects the
    // service's actual index after the switch, which may differ from
    // the requested index when the switch was a no-op or failed.
    d.register_method("comparison_config.switch_group",
        [this](const json& params) -> json {
            require_object(params);
            int group_idx = require_int_field(params, "group_index");
            int count = static_cast<int>(comparison_config_->group_count());
            if (group_idx < 0 || group_idx >= count) {
                throw RpcException(ErrorCode::InvalidParams,
                    "group_index out of range: " +
                    std::to_string(group_idx) + " (have " +
                    std::to_string(count) + " group(s))");
            }
            switch_to_comparison_group(group_idx);
            return json{
                {"entries",       static_cast<int>(entries_view().size())},
                {"current_group", comparison_config_->current_index()},
            };
        });

    // --- actions.set / actions.get ----------------------------------
    //
    // actions.set replaces the buttons that a client registered for the
    // actions panel; [] removes them.  The buttons stay until replaced
    // or until the process exits.  actions.get lists every button,
    // including those from the user's actions file.
    d.register_method("actions.set",
        [this](const json& params) -> json {
            require_object(params);
            auto it = params.find("actions");
            if (it == params.end()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "missing field: actions");
            }
            const std::string err = controller_->actions().set_session(*it);
            if (!err.empty()) {
                throw RpcException(ErrorCode::InvalidParams, err);
            }
            return json{{"count",
                static_cast<int>(controller_->actions().buttons().size())}};
        });

    // actions.run starts the command of the button at `index`, exactly
    // as a click on it does.  It returns once the command has started,
    // not when it ends.
    d.register_method("actions.run",
        [this](const json& params) -> json {
            require_object(params);
            const int index = require_int_field(params, "index");
            const int count =
                static_cast<int>(controller_->actions().buttons().size());
            if (index < 0 || index >= count) {
                throw RpcException(ErrorCode::InvalidParams,
                    "index out of range: " + std::to_string(index) +
                    " (have " + std::to_string(count) + " action(s))");
            }
            std::string error;
            if (!run_action(index, error)) {
                throw RpcException(ErrorCode::InternalError,
                    "action could not be started: " + error);
            }
            return json::object();
        });

    d.register_method("actions.get",
        [this](const json& /*params*/) -> json {
            json list = json::array();
            for (const auto& b : controller_->actions().buttons()) {
                list.push_back({
                    {"label",   b.label},
                    {"command", b.command},
                    {"key",     b.key_text},
                    {"origin",  b.origin == ActionOrigin::User ? "user"
                                                               : "session"},
                });
            }
            return json{{"actions", list}};
        });

    // --- timeline.set_frame -----------------------------------------
    //
    // Set the shared timeline frame index and re-decode all multi-frame
    // entries.  Out-of-range values are clamped.
    d.register_method("timeline.set_frame",
        [this](const json& params) -> json {
            require_object(params);
            int frame = require_int_field(params, "frame");
            if (frame < 0) {
                throw RpcException(ErrorCode::InvalidParams,
                    "frame must be >= 0");
            }
            timeline_->set_current_frame(frame);
            timeline_->clamp_to_length(entries_view());
            sync_entries_to_timeline();
            return json{{"current_frame", timeline_->current_frame()}};
        });

    // --- timeline.set_frame_offset ----------------------------------
    //
    // Set the per-entry frame offset for the given entry index and
    // re-decode so the change is visible.
    d.register_method("timeline.set_frame_offset",
        [this](const json& params) -> json {
            require_object(params);
            int idx    = require_entry_field(params, entries_view());
            int offset = require_int_field(params, "offset");
            auto& entries = entries_view();
            entries[idx].frame_offset = offset;
            sync_entries_to_timeline();
            return json{
                {"index",  idx},
                {"offset", offset},
            };
        });

    // --- library.reload_all -----------------------------------------
    //
    // Re-decode every entry from disk using the current loader backend.
    d.register_method("library.reload_all",
        [this](const json& /*params*/) -> json {
            reload_all_images();
            return json::object();
        });

    // --- library.set_loader_backend ---------------------------------
    //
    // Switch the image loader backend and optionally reload.
    d.register_method("library.set_loader_backend",
        [this](const json& params) -> json {
            require_object(params);
            const std::string& backend = require_string_field(params, "backend");
            LoaderBackend lb;
            if (backend == "imagemagick")      lb = LoaderBackend::ImageMagick;
            else if (backend == "opencv")      lb = LoaderBackend::OpenCV;
            else if (backend == "ffmpeg")      lb = LoaderBackend::FFmpeg;
            else {
                throw RpcException(ErrorCode::InvalidParams,
                    "backend must be one of: imagemagick, opencv, ffmpeg "
                    "(got \"" + backend + "\")");
            }
            controller_->set_loader_backend(lb);
            // Reload images so the change takes effect immediately.
            reload_all_images();
            return json{{"backend", backend}};
        });

    // --- metrics.compare --------------------------------------------
    //
    // PSNR / SSIM / MSE of each target against a reference, measured
    // on the images the Metrics panel measures (the display copy when
    // one exists, else the decoded frame) so both channels report the
    // same numbers.  `ref` defaults to the current reference and
    // `targets` to the rest of the selection.
    //
    // Entries outside the selection are decoded for the call and then
    // handed to the LRU, which bounds how many stay resident.  The LRU
    // touch may evict, so it runs only after the last pair: `ref_img`
    // must stay valid until then.
    d.register_method("metrics.compare",
        [this](const json& params) -> json {
            const json p = params.is_null() ? json::object()
                                            : require_object(params);
            auto& entries = entries_view();

            int ref_idx = -1;
            if (auto it = p.find("ref"); it != p.end()) {
                ref_idx = resolve_entry(*it, entries, "ref");
            } else {
                controller_->get_ref_index(ref_idx);
                if (ref_idx < 0) {
                    throw RpcException(ErrorCode::InvalidParams,
                        "no reference: select entries or pass ref");
                }
            }

            std::vector<int> targets;
            if (auto it = p.find("targets"); it != p.end()) {
                targets = resolve_entries(*it, entries, "targets");
            } else {
                for (int s : selection_->indices()) {
                    if (s != ref_idx) targets.push_back(s);
                }
            }
            if (targets.empty()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "no targets: select at least two entries or pass "
                    "targets");
            }

            auto measured = [&entries](int idx) -> const Image* {
                const auto& e = entries[idx];
                if (!e.ensure_decoded()) return nullptr;
                return e.display_image ? e.display_image.get()
                                       : e.image.get();
            };

            const Image* ref_img = measured(ref_idx);
            if (!ref_img) {
                throw RpcException(ErrorCode::InvalidParams,
                    "ref: entry " + std::to_string(ref_idx) +
                    " could not be decoded");
            }

            json results = json::array();
            for (int t : targets) {
                json r = {{"index", t}, {"path", entries[t].path}};
                if (const Image* img = measured(t)) {
                    r.update(rpc_queries::compare_images(*ref_img, *img));
                } else {
                    r["error"] = "entry could not be decoded";
                }
                results.push_back(std::move(r));
            }

            for (int t : targets) controller_->touch_lazy(t);
            controller_->touch_lazy(ref_idx);

            return json{
                {"ref", json{{"index", ref_idx},
                             {"path",  entries[ref_idx].path}}},
                {"results", std::move(results)},
            };
        });

    // --- pixel.sample -----------------------------------------------
    //
    // The pixel at native coordinate (x, y) of each entry, read the
    // way the Pixel panel reads it.  `entries` defaults to the
    // reference followed by the rest of the selection.  Entries
    // outside the selection are decoded and handed to the LRU, like
    // metrics.compare does.
    d.register_method("pixel.sample",
        [this](const json& params) -> json {
            require_object(params);
            const int x = require_int_field(params, "x");
            const int y = require_int_field(params, "y");
            auto& entries = entries_view();

            std::vector<int> targets;
            if (auto it = params.find("entries"); it != params.end()) {
                targets = resolve_entries(*it, entries, "entries");
            } else {
                int ref_idx = -1;
                controller_->get_ref_index(ref_idx);
                if (ref_idx >= 0) targets.push_back(ref_idx);
                for (int s : selection_->indices()) {
                    if (s != ref_idx) targets.push_back(s);
                }
            }
            if (targets.empty()) {
                throw RpcException(ErrorCode::InvalidParams,
                    "no entries: select entries or pass entries");
            }

            json samples = json::array();
            for (int t : targets) {
                const auto& e = entries[t];
                json sj = {{"index", t}, {"path", e.path}};
                if (e.ensure_decoded()) {
                    sj.update(rpc_queries::sample_pixel(*e.image, x, y));
                } else {
                    sj["error"] = "entry could not be decoded";
                }
                samples.push_back(std::move(sj));
                controller_->touch_lazy(t);
            }
            return json{{"x", x}, {"y", y}, {"samples", std::move(samples)}};
        });
}

} // namespace idiff

#endif // IDIFF_HAVE_RPC
