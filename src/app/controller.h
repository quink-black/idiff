#ifndef IDIFF_APP_CONTROLLER_H
#define IDIFF_APP_CONTROLLER_H

#include "core/image_loader.h"
#include "domain/action_registry.h"
#include "domain/group_key.h"
#include "domain/lazy_load_cache.h"

#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace idiff {

class ITextureUploader;
class IStatusReporter;
class ImageLibrary;
struct ImageTags;
enum class TagCategory;
class SelectionModel;
class TimelineModel;
class DiffService;
class ComparisonConfigService;
struct ComparisonGroupEntry;

// Owns every non-UI service that drives the application.  Constructed
// once per process inside App::init() after the platform IO seam (the
// texture uploader) is wired, and destroyed before that seam goes
// away.  The controller is the seam between the GUI shell (App) and
// the headless domain layer: tests instantiate the controller alone
// to exercise behaviour without bringing up SDL or ImGui.
//
// Business orchestration that touches only the domain services lives
// here.  Methods that still need access to UI-level state (status
// text, error dialog, viewport options, ...) remain on App pending a
// dedicated StatusReporter abstraction.
class AppController {
public:
    // Both collaborators are borrowed for the controller's lifetime.
    // Caller (App) must keep them alive until ~AppController returns.
    AppController(ITextureUploader& texture_uploader,
                  IStatusReporter& status_reporter);
    ~AppController();

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;

    ImageLibrary& library() noexcept;
    SelectionModel& selection() noexcept;
    TimelineModel& timeline() noexcept;
    DiffService& diff() noexcept;
    ComparisonConfigService& comparison_config() noexcept;
    ActionRegistry& actions() noexcept { return actions_; }

    // ---- Business orchestration ------------------------------------
    //
    // Each helper coordinates two or more services at once.  They are
    // exposed on the controller (rather than as inline call sequences
    // at every site) so the same flow can be exercised from headless
    // tests without bringing up the SDL / ImGui front-end.

    // Returns the reference entry index used by overlay / diff.  When
    // an explicit reference has been set (via mark_as_reference), that
    // index is returned.  Otherwise the smallest selected index is
    // used.  Returns -1 when nothing is selected.  Every other
    // selected entry is a partner compared against the reference.
    void get_ref_index(int& ref_idx) const;

    // Length of the shared timeline, i.e. the maximum number of frames
    // across all multi-frame entries (clamped to at least 1).
    int timeline_length() const;

    // Recompute every entry's display_label so duplicates of the same
    // filename are disambiguated by their parent directory.  No-op on
    // an empty library.
    void compute_display_labels();

    // Sort the library and patch the selection model so selected
    // indices follow their entries to the new positions.  Dispatches
    // on group_mode_: ByName uses stem/extension ordering, ByFolder
    // uses parent-directory ordering, None falls back to plain
    // case-insensitive filename sort.
    void sort_entries_by_name();

    bool pairwise_mode() const noexcept { return pairwise_mode_; }
    void set_pairwise_mode(bool enabled);
    void toggle_number_tag(int number, const ImageTags& filter);
    void clear_tags(TagCategory category);
    int pairwise_target(int direction, const ImageTags& filter) const;

    // Current grouping mode.  Drives the sort strategy, the
    // group_indices() key, and the comparison_key_of() namespace.
    GroupMode group_mode() const noexcept { return group_mode_; }
    void set_group_mode(GroupMode mode) { group_mode_ = mode; }

    // Return all entry indices that share the same group key as
    // `index`.  The group key depends on group_mode_: ByName uses
    // filename stem, ByFolder uses parent directory, None returns
    // just {index}.  Returns an empty set when the index is out of
    // range.
    std::set<int> group_indices(int index) const;

    // Replace the selection with all entries that share `index`'s
    // group key.  Marks diff dirty and returns true when the
    // selection actually changed.  No-op for out-of-range indices.
    bool select_group(int index);

    // Outcome of click_in_group.  Lets the caller distinguish "we
    // crossed into a different group" from "we toggled a single
    // entry inside the active group" so the UI can update its
    // anchor / texture-dirty bookkeeping accordingly.
    enum class GroupClickAction {
        Noop,      // Out-of-range index; nothing happened.
        Switched,  // Selection was replaced with the clicked group.
        Toggled,   // The single clicked entry was added / removed.
    };

    // Pairwise clicks keep the reference across visual groups. Flat
    // clicks toggle one entry. Otherwise the grouping rules are:
    //
    //   * If the current selection is empty, or contains any entry
    //     outside `index`'s group, the selection is replaced with
    //     all entries of that group (group switch -- "select all
    //     in the new group").
    //   * Otherwise (every selected entry already belongs to the
    //     same group as `index`) the entry at `index` is toggled
    //     inside the selection so the user can cherry-pick which
    //     images of the active group to compare.
    //
    // Marks diff dirty whenever the selection actually changes.
    GroupClickAction click_in_group(int index);

    // Select all entries in the inclusive range [from, to].
    // Replaces the current selection.  Out-of-range indices are
    // clamped; from > to is swapped.  Returns true if the selection
    // changed.
    bool select_range(int from, int to);

    // Move the entry at `from` to position `to` and patch the
    // selection accordingly.  Out-of-range indices are ignored; a
    // no-op move (from == to) returns immediately.
    void move_entry(int from, int to);

    // Mark the entry at `index` as the reference image: add it to
    // the selection and designate it as the reference so overlay /
    // diff use it as the "A" side.  The entry stays at its current
    // position in the library (no reordering).  Out-of-range indices
    // are ignored.  Also records the choice in the per-comparison
    // reference map so switching away and back to this comparison
    // keeps the same reference (see set_comparison_reference /
    // apply_comparison_reference).
    void mark_as_reference(int index);

    // ---- Lazy-load eviction ----------------------------------------
    //
    // The selection is the authoritative set of "resident" entries.
    // When an entry leaves the selection it is promoted to a small
    // LRU soft cache (LazyLoadCache, N=4) so a brief toggle doesn't
    // force a re-decode; when the LRU overflows the oldest entry's
    // pixels and GPU texture are released via
    // ImageLibrary::release_entry_pixels.
    //
    // on_selection_changed() must be called after every selection
    // mutation -- it diffs the previous selection against the new
    // one, updates the LRU, evicts excess entries, and marks the
    // diff cache dirty so stale partner slots are rebuilt.
    void on_selection_changed();

    // Promote `index` to the front of the LRU without changing the
    // selection.  Used by timeline scrub so the scrubbed entry
    // survives the next eviction sweep while the user is dragging
    // the slider.
    void touch_lazy(int index);

    // Query / change the LRU capacity at runtime.  Shrinking evicts
    // excess entries immediately.
    std::size_t lru_capacity() const noexcept;
    void set_lru_capacity(std::size_t capacity);
    std::size_t cpu_cache_budget() const noexcept;
    void set_cpu_cache_budget(std::size_t bytes);

    // Byte budget for decoded video frames retained by each decoder.
    // Forwarded to VideoDecoder; a no-op in FFmpeg-free builds.
    std::size_t frame_cache_budget() const noexcept;
    void set_frame_cache_budget(std::size_t bytes);

    // ---- Per-comparison reference ---------------------------------
    //
    // A "comparison" is the set of images shown together when the
    // user selects one of them in the Group-by-Name image list (or,
    // with a comparison config loaded, the items of the active
    // config group).  This is the horizontal axis -- which images
    // appear on screen at the same time.
    //
    // The "role" of an image inside a comparison (reference vs
    // candidate, or in general "A vs B vs ...") is the orthogonal
    // vertical axis.  idiff stores only the reference role -- the
    // entry the diff/overlay uses as the "A" side -- and lets
    // external clients decide which entry plays it via any rule
    // they want (directory, prefix, regex, ML, ...).  The rule
    // itself does not live in idiff: callers compute it externally
    // and call set_comparison_reference() per comparison.
    //
    // A comparison key is one of:
    //   "config:<name>"  when a comparison config is active.  <name>
    //                    is the ComparisonGroup::name, or "#<idx>"
    //                    when the config did not provide a name.
    //   "file:<stem>"    otherwise.  <stem> is group_key_from_filename
    //                    of the entry's filename (the same key the
    //                    "Group by Name" UI uses).
    // The "config:" / "file:" prefix names the *origin* of the key,
    // not the concept -- both denote a comparison.

    // One comparison as seen by external clients.
    struct ComparisonView {
        std::string key;
        std::string name;            // human-readable; same as key body
        bool current = false;        // entry indices are loaded
        std::vector<int> entries;    // indices into library_->all()
    };

    // Compute the comparison key for an entry.  Returns an empty
    // string for out-of-range indices.
    std::string comparison_key_of(int index) const;

    // Enumerate the comparisons visible to the current library.
    // When a comparison config is active, returns one ComparisonView
    // per config group (only the currently-resident one has its
    // entries populated; the rest are empty because their pixels are
    // not loaded).  Otherwise returns one ComparisonView per
    // filename-stem comparison.
    std::vector<ComparisonView> list_comparisons() const;

    // Read-only access to the per-comparison reference map.  Keys
    // are comparison keys as above; values are entry paths.
    const std::unordered_map<std::string, std::string>&
    comparison_references() const noexcept { return comparison_reference_; }

    // Pin `path` as the reference for the comparison identified by
    // `key`.  The path is not validated against the current library
    // (the comparison may not be resident); the mapping is consulted
    // lazily by apply_comparison_reference() when the comparison
    // becomes active.  Returns false when key is empty.  Pass an
    // empty path to clear the mapping for `key`.
    bool set_comparison_reference(const std::string& key,
                                  const std::string& path);

    // If a per-comparison reference is recorded for the currently
    // active comparison, and a selected entry has that path, mark
    // it as the selection's explicit reference.  No-op otherwise.
    // Called automatically after comparison switches; exposed for
    // tests.
    void apply_comparison_reference();

    // Remove the entry at `index` (destroying its texture via the
    // injected ITextureUploader), patch the selection, refresh
    // display labels and mark the diff dirty.  Out-of-range indices
    // are ignored.
    void remove_entry(int index);

    // Re-decode every multi-frame entry so it matches the shared
    // timeline index (plus each entry's per-entry frame_offset).
    // No-op for libraries with only single-frame entries.  Marks the
    // diff cache dirty when any entry actually changes; failures are
    // reported through the injected status reporter.
    void sync_entries_to_timeline();

    // Adopt the playback rate reported by the first multi-frame source
    // that carries timing metadata (video container or animated GIF).
    // Called whenever the entry set changes -- load, duplicate, remove,
    // reload -- so playback follows the file instead of the timeline's
    // built-in default.  A manual fps edit survives until the next
    // such change.
    void sync_playback_fps_from_sources();

    // Fast approximate preview for scrubbing: uses read_keyframe()
    // instead of read_frame().  Updates viewport pixels but does not
    // mark the diff cache dirty (diff is too expensive for scrub).
    void preview_entries_to_timeline();

    // Image loader backend that load_images() / reload_all_images()
    // currently honour.  Owned here so the headless tests can switch
    // backends without going through the View menu, and so the
    // reload flow can stay in the controller.
    LoaderBackend loader_backend() const noexcept;
    void set_loader_backend(LoaderBackend backend) noexcept;

    // Re-decode every entry's current frame using loader_backend().
    // Marks textures dirty for entries that actually changed and
    // marks the diff cache dirty unconditionally so the next render
    // recomputes both views.  Reports the per-batch summary
    // ("Reloaded N image(s) via <backend>") through the status
    // reporter; entries whose decode fails keep their previous
    // pixel data.
    void reload_all_images();

    // Re-decode a single entry by index from its on-disk source.
    // Marks the entry's texture dirty and the diff cache dirty on
    // success; leaves the previous pixel data intact on failure.
    // Out-of-range indices are ignored.
    void reload_entry(int index);

    // Re-decode the entries whose paths appear in `paths`.  Paths
    // not currently in the library are silently skipped.  Returns
    // the number of entries actually reloaded.
    int reload_entries_by_path(const std::vector<std::string>& paths);

    // Outcome of load_images() the caller needs to act on.  The
    // controller does every domain-level side effect (add entries,
    // sort, label, mark diff dirty, run the first-load auto-select),
    // but the viewport's comparison mode is owned by the UI layer:
    // when did_first_load_select is true the caller should switch
    // the viewport to Overlay so the new selection is visible.
    struct LoadImagesResult {
        bool did_first_load_select = false;
    };

    // Load every path as a still image entry (callers must filter
    // out paths that need a YUV-parameter modal first, since this
    // method decodes synchronously and assumes the file is self-
    // describing).  Each entry is appended via the ImageLibrary,
    // the library is then re-sorted and re-labelled; per-file
    // status is reported through the status reporter.  Returns
    // true in did_first_load_select when the library was empty
    // before the call and at least one entry was added (the caller
    // should then put the viewport in Overlay mode).  Pass
    // first_load_auto_select = false to skip the first-load
    // auto-select entirely -- callers that manage the selection
    // themselves (comparison-group switching) use this so the
    // user's viewport mode and selection survive the swap.
    LoadImagesResult load_images(const std::vector<std::string>& paths,
                                 bool first_load_auto_select = true,
                                 const std::vector<ComparisonGroupEntry>* config_entries = nullptr);

    // Append a second library entry that opens the same file as
    // `index`, shifted by `frame_offset` on the shared timeline.  This
    // lets frame N and frame N+1 of one multi-frame source be compared
    // as two ordinary A/B entries, without relaxing the path
    // deduplication in load_images().  The entry is appended without
    // re-sorting so `index` and all existing indices stay valid.
    // Returns the new entry's append index, or -1 when `index` is out
    // of range, the source has fewer than two frames, or the source
    // cannot be re-opened.  On failure `out_error` (when provided)
    // names the reason.
    int duplicate_entry(int index, int frame_offset,
                        std::string* out_error = nullptr);

    // Outcome propagated to the caller for comparison-config
    // navigation.  Mirrors LoadImagesResult: the controller does
    // every domain-level effect (load config, swap groups, drive
    // load_images, relabel) and tells the caller when the UI
    // viewport mode should change.
    struct SwitchGroupResult {
        bool did_first_load_select = false;
    };

    // Parse the JSON comparison config at `path` via
    // ComparisonConfigService, drop any previously loaded entries,
    // and immediately switch to the first group when the config is
    // non-empty.  Status messages from the parser and from the
    // group switch are forwarded through the status reporter.
    // Returns the SwitchGroupResult of the implicit switch_to(0)
    // (defaults to all-false when the config is empty or parse
    // failed) so the caller can refresh the viewport.
    SwitchGroupResult load_comparison_config(const std::string& path);
    bool save_comparison_config(const std::string& path = {});

    // Switch the active comparison group to `group_idx`, releasing
    // the previous group's pixels first.  No-op when group_idx
    // already matches the current index.  Calls load_images() for
    // the resolved local paths (auto-select disabled), then
    // overrides display labels with the human-friendly titles from
    // the config.  The selection is carried over from the previous
    // group: the new group selects as many entries as the previous
    // selection held (defaulting to the first two when the previous
    // selection was empty), so the user's "how many images am I
    // comparing" choice and the viewport mode it supports (2-up
    // Overlay, full Split grid) survive the switch.  The group's
    // comparison reference claims one of those slots: the config
    // convention seeds it with the item titled "原图" on first
    // visit, and an explicit mark-as-reference (GUI or RPC) takes
    // precedence and survives group navigation.  Status messages from
    // the service are forwarded through the status reporter.
    // did_first_load_select stays false here; only
    // load_comparison_config() (a genuinely fresh config) reports it
    // so the caller switches the viewport to Overlay.
    SwitchGroupResult switch_to_comparison_group(int group_idx);

private:
    void remember_config_tags();
    std::unique_ptr<ImageLibrary> library_;
    std::unique_ptr<SelectionModel> selection_;
    std::unique_ptr<TimelineModel> timeline_;
    std::unique_ptr<DiffService> diff_;
    std::unique_ptr<ComparisonConfigService> comparison_config_;
    ActionRegistry actions_;
    IStatusReporter* status_reporter_;
    LoaderBackend loader_backend_ = ImageLoader::default_backend();
    std::size_t frame_cache_budget_ = 512ull * 1024ull * 1024ull;

    // Current grouping mode (ByName / ByFolder / None).  Drives sort
    // strategy, group key extraction, and comparison key namespace.
    bool pairwise_mode_ = false;
    GroupMode group_mode_ = GroupMode::ByName;

    // Per-comparison reference map.  Keys are comparison keys (see
    // ComparisonView doc above); values are entry paths.  Persisted
    // across comparison switches but not across full sessions.
    // Cleared when a fresh comparison config is loaded.
    std::unordered_map<std::string, std::string> comparison_reference_;

    // LRU of entry indices that recently left the selection.  See
    // on_selection_changed / touch_lazy.
    LazyLoadCache lazy_cache_;

    // Snapshot of the selection at the end of the last call to
    // on_selection_changed().  Used to compute the diff against the
    // current selection so entries that left get inserted into the
    // LRU and entries that entered get removed.
    std::set<int> last_selection_;
};

} // namespace idiff

#endif // IDIFF_APP_CONTROLLER_H
