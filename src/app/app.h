#ifndef IDIFF_APP_H
#define IDIFF_APP_H

#include "app/measurement.h"
#include "core/channel_view.h"
#include "core/image_comparator.h"
#include "app/texture_types.h"
#include "core/image.h"
#include "core/metrics_engine.h"
#include "domain/comparison_config_service.h"
#include "domain/group_key.h"
#include "domain/image_tags.h"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;

namespace idiff {

class Image;
class MediaSource;
class Viewport;
class MetricsPanel;
class PropertiesPanel;
class AppController;
class ImageLibrary;
class SelectionModel;
class TimelineModel;
class DiffService;
class ComparisonConfigService;
struct YuvStreamParams;
#ifdef IDIFF_HAVE_FFMPEG
class YuvRawSource;
#endif

#ifdef IDIFF_HAVE_RPC
namespace rpc {
class Dispatcher;
class RpcServer;
} // namespace rpc
#endif

// Forward declaration is not sufficient because App stores a default-
// initialized ChannelViewMode value; the full enum definition is needed.
// Defined in core/channel_view.h.

struct ImageEntry {
    std::string path;
    std::string filename;
    std::string display_label;
    // When true, display_label was set by an external source (comparison-
    // config title, SR result name) and compute_display_labels() must
    // preserve it verbatim instead of deriving a path-based label.
    bool label_custom = false;
    // A suffix appended after the path-derived label by
    // compute_display_labels(), e.g. " (300 frames)" for multi-frame
    // sources.  Kept separate so the path-disambiguation logic can
    // rebuild the label without losing the suffix.
    std::string label_suffix;
    // Source of pixel data.  For still images, this is an ImageFileSource
    // with frame_count() == 1.  For video streams (e.g. raw YUV) it
    // exposes multiple frames.  The field is always non-null for an
    // entry that was successfully added by load_images().
    std::unique_ptr<MediaSource> source;
    // Cached decoded frame for the current frame index.  Under the
    // lazy-load model, pixels are only resident while the entry is in
    // the selection (or in the LRU soft cache).  Call ensure_decoded()
    // before accessing -- it decodes on demand from `source`.
    // Marked mutable so ensure_decoded() can be const and callable
    // from paths that take const ImageEntry& (e.g. DiffService).
    mutable std::unique_ptr<Image> image;
    mutable std::unique_ptr<Image> display_image;
    // Allocated only for visible charts. Tied to native pixels, not GPU uploads.
    std::unique_ptr<Histogram> histogram;
    bool is_still_image() const noexcept;
    const Histogram* still_histogram();
    SDL_Texture* texture = nullptr;
    std::vector<TextureTile> texture_tiles;
    int tex_w = 0;
    int tex_h = 0;
    bool texture_dirty = true;

    // Cached metadata from the last decode.  Persists across
    // release_pixel_data() so the UI can show dimensions / format
    // without holding decoded pixels in memory.  Default-constructed
    // (dims=0, format=Unknown) until the first decode succeeds.
    mutable ImageInfo cached_info;
    mutable bool image_decoded = false;

    // Decode the current frame from source if not already resident.
    // Returns true if `image` is available after the call.  Must be
    // called before accessing entry.image when the entry may have been
    // lazy-loaded.  Defined in controller.cpp where MediaSource is
    // complete.  Only restores `image`; `display_image` is rebuilt by
    // App::update_display_image.
    bool ensure_decoded() const;

    // Reset pixel state without touching the GPU texture.  The caller
    // is responsible for destroying the texture via ITextureUploader
    // first; ImageLibrary::release_entry_pixels does this.  Defined
    // inline because it is just field resets.
    void release_pixel_data() {
        image.reset();
        display_image.reset();
        histogram.reset();
        image_decoded = false;
        texture = nullptr;
        texture_tiles.clear();
        tex_w = 0;
        tex_h = 0;
        texture_dirty = true;
    }

    // Multi-frame bookkeeping (only meaningful when source->frame_count() > 1).
    // frame_offset is a user-tunable per-entry shift applied to the shared
    // timeline index so two streams that start at different frames can be
    // aligned.  cached_frame remembers which frame `image` currently holds;
    // it is used to avoid re-decoding when the effective frame has not
    // changed.
    int frame_offset = 0;
    int cached_frame = 0;

    // Measurements anchored in this image's native pixel coordinates.
    // Populated when the viewport's measurement set is saved back on
    // selection change; loaded when the image is shown again.
    std::vector<Measurement> measurements;
    int next_measurement_id = 1;
    ImageTags tags;
    bool remote_source = false; // path may refer to a cached URL rather than an original file.
    bool has_local_source() const {
        return !remote_source && !path.empty() && path.find("://") == std::string::npos;
    }
    int config_item = -1; // Index in the active group, independent of display order.
};

// One heatmap comparing A to a specific partner entry.  The partner index
// (into entries_) is kept alongside the texture so the status bar and Save
// flow can map a hovered cell back to "A vs <partner>" without recomputing.
struct DiffSlot {
    int partner_entry_idx = -1;
    std::unique_ptr<Image> image;
    SDL_Texture* texture = nullptr;
    std::vector<TextureTile> texture_tiles;
    int tex_w = 0;
    int tex_h = 0;
    double normalization_max = 255.0;
    std::uint64_t tile_tick = 0;
};

class App {
public:
    App();
    ~App();

    bool init(SDL_Window* window, SDL_Renderer* renderer);
    void shutdown();
    void frame();
    // Lightweight background tick for when the window is minimized or
    // hidden.  Drains the RPC queue and polls file-watcher / SR tasks
    // without running any ImGui rendering.
    void tick_idle();

    // Install a callback that is invoked whenever an RPC/MCP request
    // is actually dispatched (drain() returns > 0).  The main loop
    // uses this to wake the IdleTracker so it transitions out of the
    // idle state and resumes rendering on the next iteration.
    using IdleWakeFn = std::function<void()>;
    void set_idle_wake_callback(IdleWakeFn fn);

    void load_images(const std::vector<std::string>& paths);

    // Called when the user requests to quit (e.g. closes the window or
    // presses Alt+F4).  Sets the internal quit flag so wants_quit()
    // returns true next frame.
    void request_quit();
    // Returns true once the app is ready to exit (request_quit() has
    // been called).
    bool wants_quit() const;

    // Snapshot the current media paths into settings, then signal the
    // event loop to exit so main() can re-exec the binary.
    void request_restart();
    // True after request_restart() has armed a restart.  main() checks
    // this after the event loop exits.
    bool wants_restart() const noexcept;

    // Dispatch entry for any "user asked to open these files" flow
    // (menu, drag & drop, side-bar button, command-line args, ...).
    // Paths with a `.json` extension are routed to the comparison-
    // config loader; everything else is forwarded to load_images().
    // Mixing both kinds in a single call is supported: the first JSON
    // wins and replaces the current session, any other paths are
    // ignored with a status-bar note so the user isn't silently left
    // with a half-loaded state.
    void load_paths(const std::vector<std::string>& paths);

    const std::vector<ImageEntry>& entries() const noexcept;
    const std::set<int>& selected() const noexcept;

    // Return and clear any saved session_paths from settings, persisting
    // the cleared state.  Called by main() at startup so a stale
    // session never re-fires on a later normal launch.  Returns empty
    // when no session was saved.
    std::vector<std::string> consume_session_paths();

private:
    void setup_dock_layout();
    void render_toolbar();
    void render_image_list();
    void render_viewport();
    void render_right_sidebar();
    void render_status_bar();
    // Push the viewport's current hover position into the pixel
    // inspector panel so the Hover row stays in sync.  Resolves the
    // hovered viewport slot back to the underlying ImageEntry (or, in
    // Difference mode, the diff slot's image) and converts the native
    // pixel coordinate to (u, v) using the source image's resolution.
    void update_pixel_inspector_hover();

    void open_file_dialog();
    void save_viewport_dialog();
    void save_settings();
    // Open a comparison-config JSON file.  Lets the user describe several
    // groups of image URLs in a single document; we then download (with
    // disk caching) one group at a time and feed the cached local paths
    // into load_images().  Decoupling "fetch" from "decode" keeps memory
    // bounded to whatever the current group needs.
    void open_comparison_config_dialog();
    void save_comparison_config(bool save_as);
    // Parse a comparison-config JSON file from disk and take it over as
    // the current session (tearing down any previously-loaded images
    // and previous config first).  Shared by the dedicated "Open
    // Comparison Config..." menu item and by the generic load_paths()
    // dispatch when the user picks / drops a `.json` file through any
    // other entry point.  On parse error the status bar is updated and
    // the current state is left untouched.
    void load_comparison_config_from_path(const std::string& path);
    // Swap the currently-loaded entries for the contents of
    // comparison_groups_[group_idx].  Images belonging to the previous
    // group are unloaded first so only one group's worth of pixels is
    // resident in memory at a time.  Out-of-range indices are ignored.
    void switch_to_comparison_group(int group_idx);
    // Move to the neighbouring group.  Reports on the status bar when
    // the current group is already the first or last one.
    void step_comparison_group(GroupStep step);
    // Starts the command of the actions-panel button at `index` of
    // ActionRegistry::buttons().  Returns false and sets `error` when the
    // index is out of range or the command cannot be started; the status
    // bar reports the failure as well.
    bool run_action(int index, std::string& error);
    // Reports the commands that ended since the previous call.
    void poll_actions();
    void remove_entry(int index);
    void reload_all_images();
    void update_display_image(int index);
    void upload_texture(ImageEntry& entry);
    void update_source_tiles();
    void compute_display_labels();
    void sort_entries_by_name();
    // Re-sort and refresh selection after the group mode changes at
    // runtime (RPC or UI).  Reads the current mode from state_.
    void apply_group_mode();
    void move_entry(int from, int to);

#ifdef IDIFF_HAVE_FFMPEG
    // Pop up the YUV-parameters modal for the next file in
    // pending_yuv_paths_, if any.  Called from frame() after panels so
    // the dialog renders on top.
    void render_yuv_params_dialog();
    // Build a YuvRawSource for the given path+params and append it as a
    // new ImageEntry.  Returns true on success.
    bool add_yuv_entry(const std::string& path, const YuvStreamParams& params);
    // Rebuild the YUV source for an existing entry with new decoder
    // parameters.  Keeps the entry in place (preserving selection, A/B
    // assignment, list order); refreshes cached frame, display label and
    // marks textures / diff dirty.  Returns true on success; on failure
    // the existing source is left intact and a status message is set.
    bool update_yuv_entry_params(int index, const YuvStreamParams& params);
    // Arm the YUV parameters dialog in "edit" mode for the given entry
    // index.  Seeds the dialog with the entry's current parameters so the
    // user can fix a misconfigured stream without reloading.
    void begin_edit_yuv_entry(int index);
#endif

    // Timeline bar rendered above the status bar when at least one entry
    // exposes more than one frame.  Returns the bar height in pixels
    // (0 when not drawn) so frame() can shrink the docking area by that
    // amount.
    float render_timeline_bar();
    // Returns the length of the shared timeline, i.e. the maximum number
    // of frames across all multi-frame entries (clamped to at least 1).
    int timeline_length() const;
    // Re-decode frames for every multi-frame entry so they match the
    // current timeline index (plus each entry's per-entry frame_offset).
    // No-op for single-frame entries.  Marks textures and diff dirty on
    // any actual change.
    void sync_entries_to_timeline();
    // Fast approximate preview for scrubbing: uses keyframe decode
    // instead of exact frame decode.  Updates viewport without
    // recomputing diff.
    void preview_entries_to_timeline();

    // Returns the reference entry index used by overlay / diff.  The
    // reference is the smallest selected index, or -1 when the
    // selection is empty.  Every other selected entry is a partner
    // compared against the reference.
    void get_ref_index(int& ref_idx) const;

    // Render an error notification popup (modal dialog).
    void render_error_dialog();
    // Render the file-changed-on-disk reload prompt.
    void render_reload_dialog();
    // Poll the file watcher and trigger the reload dialog if files changed.
    void poll_file_watcher();

#ifdef IDIFF_HAVE_RPC
    // Wire the 7 Phase-1 method handlers into rpc_dispatcher_.  Defined
    // in app_rpc_methods.cpp so the RPC method bodies can be developed
    // independently of the rest of App without bloating app.cpp.
    // Called from init() right after the dispatcher is constructed.
    void register_rpc_methods();

    // Accessor for the methods file -- viewport_ lives inside the
    // private State struct and app_rpc_methods.cpp does not see State's
    // definition.  Defined in app.cpp.
    Viewport& rpc_viewport() noexcept;

    // Reveal parameters, used by state.get / view.set_reveal.  They
    // live inside the opaque State struct; these accessors expose them
    // to app_rpc_methods.cpp without leaking State.  Defined in app.cpp.
    RevealOptions& rpc_reveal_options() noexcept;
    const RevealOptions& rpc_reveal_options() const noexcept;

    // Rebuild the diff cache immediately for the single-image reveal
    // view (reveal=true) or the pairwise difference view.  The
    // screenshot composer reads slots directly and never triggers a
    // render, so a client that changes mode and captures in one burst
    // would otherwise capture the previous mode's slots.  Defined in
    // app.cpp.
    void rpc_refresh_diff(bool reveal);

    // Group-mode runtime flag, used by selection.set (to enforce the
    // single-comparison invariant), state.get (to report it), and
    // view.set_group_mode (to change it).  The flag lives inside the
    // opaque State struct; these accessors expose it to
    // app_rpc_methods.cpp without leaking State.  The setter mirrors
    // the GUI combo: it updates the flag, syncs the controller, and
    // persists settings, but does not re-select -- changing the mode
    // only affects how subsequent clicks / selections behave.
    // Defined in app.cpp.
    GroupMode rpc_group_mode() const noexcept;
    void rpc_set_group_mode(GroupMode mode);
    // Legacy alias for rpc_group_mode() that maps ByName/ByFolder ->
    // true and None -> false.  Kept so old RPC clients calling
    // view.set_group_by_name keep working.
    bool rpc_group_by_name() const noexcept;
    void rpc_set_group_by_name(bool on);

    // Identity getters used by app.identity / app.list_instances and
    // by the status-bar chip.  Returned strings are empty when the
    // server failed to start (no identity to report).  Defined in
    // app.cpp; app_rpc_methods.cpp calls these to avoid leaking State.
    int rpc_pid() const noexcept;
    const std::string& rpc_socket_path() const noexcept;
    const std::string& rpc_identity() const noexcept;
#endif

public:
    // Public read-only identity accessor used by the status-bar
    // renderer (which does not see App's private interface).  Returns
    // an empty string when the RPC server is disabled or failed to
    // start.
    const std::string& identity_label() const noexcept;
    const std::string& identity_socket_path() const noexcept;

private:

    struct State;
    std::unique_ptr<State> state_;

    // Owns every non-UI service.  Constructed in App::init() once the
    // texture uploader is available and destroyed before App::shutdown
    // tears that uploader down.  The library_ / selection_ / ...
    // members below are non-owning observers refreshed from the
    // controller after construction; they exist only so the existing
    // call sites can keep using `library_->X` directly.  Any new code
    // should prefer controller_->library() etc.
    std::unique_ptr<AppController> controller_;

    // Non-owning views into controller_.  Null between App() and
    // App::init(); set to controller_-owned services in init().  Never
    // delete through these; the controller manages lifetime.
    ImageLibrary* library_ = nullptr;
    SelectionModel* selection_ = nullptr;
    TimelineModel* timeline_ = nullptr;
    DiffService* diff_service_ = nullptr;
    ComparisonConfigService* comparison_config_ = nullptr;

    // Convenience accessors so call sites can keep using the same
    // syntactic form (`entries_view()[i]`, `entries_view().size()`) as
    // the previous `entries_` member without churning every read site
    // when ownership moved into ImageLibrary.
    std::vector<ImageEntry>& entries_view() noexcept;
    const std::vector<ImageEntry>& entries_view() const noexcept;

    bool first_frame_ = true;
    // True while a selection-zoom drag was initiated with Ctrl+left-click
    // (as opposed to right-click).  Determines which mouse-up event ends
    // the selection.
    bool sel_drag_is_ctrl_ = false;
    // Set by request_restart() so main() knows to re-exec the binary
    // after the event loop exits and shutdown completes.
    bool restart_requested_ = false;
    // Set by request_quit() so main() knows to exit the event loop.
    bool quit_requested_ = false;

    // Callback invoked when RPC/MCP requests are dispatched.  Set by
    // main.cpp to idle_tracker.on_mcp_activity so the IdleTracker
    // transitions out of idle and resumes rendering.
    IdleWakeFn idle_wake_fn_;

    // Maps each slot index passed to Viewport::render (in order) back to
    // the corresponding entries_ index.  Populated by render_viewport() and
    // consumed by render_status_bar() to map the viewport's hover pixel
    // back to a concrete image.
    std::vector<int> viewport_slot_to_entry_;

#ifdef IDIFF_HAVE_RPC
    // JSON-RPC 2.0 server.  The dispatcher owns method handlers and is
    // pumped on the main thread once per frame() via rpc_server_->drain();
    // the server itself runs an Asio I/O thread that handles the UDS
    // socket I/O.  Handlers are registered in init() and the server
    // bound to /tmp/idiff-<pid>.sock.  Both are torn down in shutdown().
    //
    // Order matters: rpc_server_ borrows rpc_dispatcher_ by reference,
    // so the dispatcher must outlive the server.  Declaring them in
    // this order (dispatcher first) guarantees correct destruction.
    std::unique_ptr<rpc::Dispatcher> rpc_dispatcher_;
    std::unique_ptr<rpc::RpcServer>  rpc_server_;
#endif

    // Last known channel view mode, tracked so we can detect changes
    // triggered inside the Viewport combo and mark textures dirty.
    ChannelViewMode last_channel_view_mode_ = ChannelViewMode::None;
};

} // namespace idiff

#endif // IDIFF_APP_H
