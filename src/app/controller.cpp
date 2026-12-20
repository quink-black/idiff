#include "app/controller.h"

#include "app/status_reporter.h"
#include "core/image.h"
#include "core/image_loader.h"
#include "core/media_source.h"
#ifdef IDIFF_HAVE_FFMPEG
#include "core/video_decoder.h"
#include "core/video_file_source.h"
#endif
#if defined(IDIFF_HAVE_MAGICK) && !defined(IDIFF_HAVE_FFMPEG)
#include "core/gif_magick_source.h"
#endif
#include "domain/comparison_config_service.h"
#include "domain/diff_service.h"
#include "domain/group_key.h"
#include "domain/image_library.h"
#include "domain/selection_model.h"
#include "domain/timeline_model.h"
#include "util/logger.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace idiff {

bool ImageEntry::is_still_image() const noexcept {
    return dynamic_cast<const ImageFileSource*>(source.get()) != nullptr;
}

const Histogram* ImageEntry::still_histogram() {
    if (!is_still_image() || !image) return nullptr;
    if (!histogram) {
        auto result = MetricsEngine().compute_histogram(*image);
        if (result) histogram = std::make_unique<Histogram>(std::move(*result));
    }
    return histogram.get();
}

bool ImageEntry::ensure_decoded() const {
    if (image_decoded && image) return true;
    if (!source) return false;
    auto img = source->read_frame(cached_frame);
    if (!img) return false;
    cached_info = img->info();
    image = std::move(img);
    image_decoded = true;
    return true;
}

AppController::AppController(ITextureUploader& texture_uploader,
                             IStatusReporter& status_reporter)
    : library_(std::make_unique<ImageLibrary>(texture_uploader)),
      selection_(std::make_unique<SelectionModel>()),
      timeline_(std::make_unique<TimelineModel>()),
      diff_(std::make_unique<DiffService>(texture_uploader)),
      comparison_config_(std::make_unique<ComparisonConfigService>()),
      status_reporter_(&status_reporter) {}

AppController::~AppController() = default;

ImageLibrary& AppController::library() noexcept { return *library_; }
SelectionModel& AppController::selection() noexcept { return *selection_; }
TimelineModel& AppController::timeline() noexcept { return *timeline_; }
DiffService& AppController::diff() noexcept { return *diff_; }
ComparisonConfigService& AppController::comparison_config() noexcept {
    return *comparison_config_;
}

namespace {

// Compare filenames by (stem, extension) so that a "base" name like
// "kid.jpg" sorts before its derived siblings ("kid-pisa.jpg",
// "kid-pisa-v0.jpg").  The default std::string operator< puts '-'
// (0x2D) before '.' (0x2E) which is the wrong answer here: the user
// expects the shorter root name to come first.
bool filename_less(const std::string& a, const std::string& b) {
    auto [a_stem, a_ext] = idiff::split_stem_ext(a);
    auto [b_stem, b_ext] = idiff::split_stem_ext(b);
    if (a_stem != b_stem) return a_stem < b_stem;
    return a_ext < b_ext;
}

} // namespace

void AppController::get_ref_index(int& ref_idx) const {
    selection_->get_ref_index(ref_idx);
}

int AppController::timeline_length() const {
    return TimelineModel::length(library_->all());
}

void AppController::compute_display_labels() {
    auto& entries = library_->all();
    if (entries.empty()) return;

    // Split each path into its directory-prefix and filename-suffix
    // components so we can grow the shown prefix only as far as needed
    // to make every entry's label unique (e.g. foo/abc/1.png vs
    // bar/abc/1.png instead of always the full path).
    struct Parts {
        std::vector<std::string> dirs;
        std::string name;
    };
    std::vector<Parts> parts(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string& p = entries[i].path;
        size_t start = 0;
        std::vector<std::string> comps;
        for (;;) {
            size_t sep = p.find_first_of("/\\", start);
            if (sep == std::string::npos) {
                parts[i].name = p.substr(start);
                break;
            }
            // Skip the empty token produced by a leading path separator
            // (e.g. the root "/") so it does not appear in the label.
            if (sep > start) {
                comps.push_back(p.substr(start, sep - start));
            }
            start = sep + 1;
        }
        parts[i].dirs = std::move(comps);
    }

    // Entries marked label_custom (comparison-config titles, SR result
    // names) keep their display_label verbatim; we only derive labels
    // for entries still carrying their plain filename.
    std::vector<bool> custom(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        custom[i] = entries[i].label_custom;
    }

    // Build the derived label for one entry from its trailing `keep`
    // directory components plus the filename.  Emits at least the
    // immediate parent directory so the entry's origin is always visible
    // (e.g. output/1.jpeg vs input/1.jpg); directory components grow only
    // as needed for uniqueness, keeping the result to the shortest
    // distinguishing path suffix.
    auto build_label = [](const Parts& p, int keep) {
        int start = static_cast<int>(p.dirs.size()) - keep;
        if (start < 0) start = 0;
        std::string label;
        for (int j = start; j < static_cast<int>(p.dirs.size()); ++j) {
            if (!label.empty()) label += "/";
            label += p.dirs[j];
        }
        if (!label.empty()) label += "/";
        label += p.name;
        return label;
    };

    // Each entry carries its own `keep` (how many trailing directory
    // components it shows).  Always begin with the immediate parent
    // directory; grow an entry's depth only when its own label still
    // collides with another entry.  A shared global depth would
    // over-qualify unrelated entries (e.g. forcing z/2.png to y/z/2.png
    // just because two 1.png files needed more path).  Iterate to a
    // fixpoint so every entry keeps only the shortest distinguishing
    // suffix.
    std::vector<int> keep(entries.size(), 1);
    int max_keep = 0;
    for (const auto& p : parts) {
        max_keep = std::max(max_keep, static_cast<int>(p.dirs.size()));
    }
    for (;;) {
        std::vector<std::string> labels(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            labels[i] = custom[i] ? entries[i].display_label
                                  : build_label(parts[i], keep[i]);
        }
        bool changed = false;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (custom[i]) continue;
            for (size_t j = 0; j < entries.size(); ++j) {
                if (j == i) continue;
                if (labels[i] == labels[j] && keep[i] < max_keep) {
                    ++keep[i];
                    changed = true;
                    break;
                }
            }
        }
        if (!changed) break;
    }

    for (size_t i = 0; i < entries.size(); ++i) {
        if (!custom[i]) {
            entries[i].display_label =
                build_label(parts[i], keep[i]) + entries[i].label_suffix;
        }
    }
}

void AppController::sort_entries_by_name() {
    std::vector<int> remap;
    switch (group_mode_) {
        case GroupMode::ByFolder:
            remap = library_->sort_by_directory();
            break;
        case GroupMode::None:
            remap = library_->sort_by_filename();
            break;
        case GroupMode::ByName:
        default:
            remap = library_->sort_with(&filename_less);
            break;
    }
    selection_->apply_remap(remap);
    // Pairwise keeps its selection when the grouping order changes.
    // Cached diff slots still refer to the old entry indices.
    if (pairwise_mode_) diff_->mark_dirty();
}

namespace {

// Extract the group key for an entry according to the active mode.
// ByName: filename stem.  ByFolder: parent directory.  None: the
// filename itself (so group_indices returns only the entry).
std::string group_key_for_entry(const idiff::ImageEntry& entry,
                                idiff::GroupMode mode) {
    switch (mode) {
        case idiff::GroupMode::ByFolder:
            return idiff::group_key_from_directory(entry.path);
        case idiff::GroupMode::None:
            return entry.filename;
        case idiff::GroupMode::ByName:
        default:
            return idiff::group_key_from_filename(entry.filename);
    }
}

} // namespace

std::set<int> AppController::group_indices(int index) const {
    const int n = static_cast<int>(library_->all().size());
    if (index < 0 || index >= n) return {};

    if (group_mode_ == GroupMode::None) return {index};

    // An active comparison config redefines grouping.  The library
    // holds exactly the currently loaded comparison group, so both
    // ByName and ByFolder resolve to "the whole config group".
    // Per-file keys would fragment the group here: config titles
    // replace the filenames (so stems no longer match) and every
    // entry sits in its own cache subfolder (so directories differ).
    if (comparison_config_->has_config()) {
        std::set<int> result;
        for (int i = 0; i < n; ++i) result.insert(i);
        return result;
    }

    const auto& entries = library_->all();
    std::string key = group_key_for_entry(entries[index], group_mode_);

    std::set<int> result;
    for (int i = 0; i < n; ++i) {
        if (group_key_for_entry(entries[i], group_mode_) == key) {
            result.insert(i);
        }
    }
    return result;
}

void AppController::set_pairwise_mode(bool enabled) {
    if (enabled == pairwise_mode_) return;
    pairwise_mode_ = enabled;
    if (enabled && !selection_->empty()) {
        int ref = -1;
        get_ref_index(ref);
        mark_as_reference(ref);
    }
}

void AppController::toggle_number_tag(int number, const ImageTags& filter) {
    if (number < 1 || number > 9) return;
    int ref = -1;
    if (pairwise_mode_ && selection_->size() > 1) get_ref_index(ref);
    for (int index : selection_->indices()) {
        if (index == ref || index < 0 || index >= static_cast<int>(library_->size())) continue;
        auto& tags = library_->at(index).tags;
        if (tags.matches(filter)) tags.numbers.flip(number - 1);
    }
}

void AppController::clear_tags(TagCategory category) {
    remember_config_tags();
    bool changed = comparison_config_->clear_tags(category);
    for (auto& entry : library_->all()) changed |= entry.tags.clear(category);
    status_reporter_->set_status(changed ? "Tags cleared" : "No matching tags to clear");
}

int AppController::pairwise_target(int direction, const ImageTags& filter) const {
    if (!pairwise_mode_ || (direction != 1 && direction != -1)) return -1;
    int ref = -1;
    get_ref_index(ref);
    int anchor = ref;
    for (int index : selection_->indices())
        if (index != ref) anchor = index;
    const int count = static_cast<int>(library_->size());
    if (anchor < 0 && direction < 0) anchor = count;
    for (int i = anchor + direction; i >= 0 && i < count; i += direction)
        if (library_->at(i).tags.matches(filter)) return i;
    return -1;
}

bool AppController::select_group(int index) {
    auto group = group_indices(index);
    if (group.empty()) return false;
    std::set<int> previous;
    if (pairwise_mode_) previous = selection_->indices();
    bool changed = selection_->replace(std::move(group));
    // Resolve the group's saved reference before trimming the selection.
    apply_comparison_reference();
    if (changed) on_selection_changed();
    return pairwise_mode_ ? selection_->indices() != previous : changed;
}

AppController::GroupClickAction AppController::click_in_group(int index) {
    if (index < 0 || index >= static_cast<int>(library_->all().size()))
        return GroupClickAction::Noop;
    if (pairwise_mode_) {
        int ref = -1;
        get_ref_index(ref);
        if (ref < 0) {
            mark_as_reference(index);
            return GroupClickAction::Toggled;
        }
        if (!selection_->replace({ref, index})) return GroupClickAction::Noop;
        selection_->set_reference(ref);
        on_selection_changed();
        return GroupClickAction::Toggled;
    }
    if (group_mode_ == GroupMode::None) {
        selection_->toggle(index);
        on_selection_changed();
        return GroupClickAction::Toggled;
    }
    auto group = group_indices(index);

    // Decide whether the click stays inside the currently selected
    // group or crosses over.  "Inside" means every selected index
    // already belongs to the clicked entry's group (and there is at
    // least one selected entry to anchor the comparison; an empty
    // selection is treated as "no active group" and therefore counts
    // as crossing over so the user gets a useful initial selection).
    const auto& sel = selection_->indices();
    bool inside = !sel.empty();
    for (int s : sel) {
        if (group.find(s) == group.end()) {
            inside = false;
            break;
        }
    }

    if (inside) {
        // Same group: toggle just this single entry so the user can
        // narrow / widen the comparison within the active group.
        selection_->toggle(index);
        diff_->mark_dirty();
        on_selection_changed();
        return GroupClickAction::Toggled;
    }

    // Crossing groups: replace the selection with every member of
    // the new group, matching the "click another group switches and
    // selects all" UX.
    bool changed = selection_->replace(std::move(group));
    if (changed) {
        diff_->mark_dirty();
        on_selection_changed();
    }
    apply_comparison_reference();
    return GroupClickAction::Switched;
}

bool AppController::select_range(int from, int to) {
    const int n = static_cast<int>(library_->all().size());
    if (n == 0) return false;
    from = std::max(0, std::min(from, n - 1));
    to = std::max(0, std::min(to, n - 1));
    if (pairwise_mode_) return click_in_group(to) != GroupClickAction::Noop;
    if (from > to) std::swap(from, to);

    std::set<int> range;
    for (int i = from; i <= to; ++i) range.insert(i);
    bool changed = selection_->replace(std::move(range));
    if (changed) {
        diff_->mark_dirty();
        on_selection_changed();
    }
    return changed;
}

void AppController::move_entry(int from, int to) {
    if (from == to) return;
    const int n = static_cast<int>(library_->all().size());
    if (from < 0 || from >= n) return;
    if (to < 0 || to >= n) return;

    auto remap = library_->move(static_cast<std::size_t>(from),
                                static_cast<std::size_t>(to));
    selection_->apply_remap(remap);
    // Reordering can change which entry plays the reference role
    // (selection is a sorted set so the smallest index is the
    // reference) and invalidates the partner_entry_idx values cached
    // inside DiffService's slots.  Mark the diff dirty so it
    // recomputes against the new mapping; without this the viewport
    // keeps showing the previous heatmap pixels even though the slot
    // labels have shifted to point at different entries.
    diff_->mark_dirty();
    on_selection_changed();
}

void AppController::mark_as_reference(int index) {
    const int n = static_cast<int>(library_->all().size());
    if (index < 0 || index >= n) return;

    std::string key = comparison_key_of(index);

    // Preserve the "selection lives in one comparison" invariant
    // that the GUI's Group-by-Name UI relies on.  When the current
    // selection is a coherent single-comparison set AND the new
    // entry belongs to a different comparison, narrow the selection
    // to the new comparison before inserting -- the same behaviour
    // as click_in_group()'s group-switch branch.
    //
    // Heterogeneous / empty selections (flat-mode usage) fall
    // through to the legacy insert path so cross-comparison flat
    // selections still work.
    //
    // This matters most for RPC sweeps that mark a reference per
    // comparison: without the narrowing, each call would grow the
    // selection across comparison boundaries and leave the viewport
    // diffing unrelated images.  With the narrowing, only the
    // last-marked entry's comparison stays resident in selection;
    // every previous mark is recorded in comparison_reference_ for
    // use when its comparison is revisited.
    const auto& sel = selection_->indices();
    if (pairwise_mode_) {
        int ref = -1;
        get_ref_index(ref);
        // Promoting the candidate swaps roles. Otherwise only the old
        // reference leaves the pair.
        if (ref >= 0 && !selection_->contains(index)) selection_->erase(ref);
    } else if (!sel.empty() && !key.empty()) {
        std::string active = comparison_key_of(*sel.begin());
        if (active != key && !active.empty()) {
            bool coherent = true;
            for (int s : sel) {
                if (comparison_key_of(s) != active) {
                    coherent = false;
                    break;
                }
            }
            if (coherent) {
                auto members = group_indices(index);
                if (!members.empty()) {
                    selection_->replace(std::move(members));
                }
            }
        }
    }

    // Ensure the entry is part of the selection so overlay / diff
    // actually use it, then designate it as the reference.  No
    // library reordering needed -- the explicit reference decouples
    // "which image is A" from "which image has the smallest index".
    selection_->insert(index);
    selection_->set_reference(index);

    // Persist the choice per comparison so switching away and back
    // keeps the same reference.  The key for an entry depends on
    // whether a comparison config is active or not (see
    // comparison_key_of).
    if (!key.empty()) {
        comparison_reference_[key] = library_->all()[index].path;
    }

    diff_->mark_dirty();
    on_selection_changed();
}

void AppController::on_selection_changed() {
    if (pairwise_mode_ && !selection_->empty()) {
        int ref = -1;
        get_ref_index(ref);
        const int n = static_cast<int>(library_->all().size());
        // Group and bulk selections may contain more than one partner.
        if (selection_->size() > 2) {
            std::set<int> pair{ref};
            for (int idx : selection_->indices()) {
                if (idx != ref && idx >= 0 && idx < n) {
                    pair.insert(idx);
                    break;
                }
            }
            selection_->replace(std::move(pair));
        }
        selection_->set_reference(ref);
        for (int idx : selection_->indices()) {
            if (idx >= 0 && idx < n) library_->all()[idx].texture_dirty = true;
        }
    }
    const auto& current = selection_->indices();

    // Entries that left the selection go to the front of the LRU
    // (most-recently-departed).  Entries that entered are removed
    // from the LRU -- their pixels stay resident while selected.
    for (int idx : last_selection_) {
        if (!selection_->contains(idx) &&
            idx >= 0 && idx < static_cast<int>(library_->all().size())) {
            const auto& entry = library_->all()[static_cast<std::size_t>(idx)];
            std::size_t bytes = entry.image ? entry.image->resident_bytes() : 0;
            if (entry.display_image) bytes += entry.display_image->resident_bytes();
            lazy_cache_.touch(idx, bytes);
        }
    }
    for (int idx : current) {
        lazy_cache_.remove(idx);
    }

    // Evict the oldest entries beyond capacity.  Each evicted entry
    // has its pixels and GPU texture released; the diff cache is
    // marked dirty so any stale partner slots are rebuilt against
    // the (now-empty) image.
    lazy_cache_.evict_excess([this](int idx) {
        library_->release_entry_pixels(static_cast<std::size_t>(idx));
    });

    last_selection_ = current;

    // The diff cache may hold slots pointing at entries whose pixel
    // state just changed (either they entered the selection and need
    // re-decoding, or they were evicted).  Mark dirty so the next
    // update recomputes against current state.
    diff_->mark_dirty();
}

void AppController::touch_lazy(int index) {
    if (index < 0 || index >= static_cast<int>(library_->all().size())) return;
    // Selected entries are never in the LRU -- they stay resident
    // unconditionally.  Skipping the touch here preserves that
    // invariant when the caller (e.g. timeline scrub) touches every
    // decoded entry without filtering by selection.
    if (selection_->contains(index)) return;
    const auto& entry = library_->all()[static_cast<std::size_t>(index)];
    std::size_t bytes = entry.image ? entry.image->resident_bytes() : 0;
    if (entry.display_image) bytes += entry.display_image->resident_bytes();
    lazy_cache_.touch(index, bytes);
    lazy_cache_.evict_excess([this](int idx) {
        library_->release_entry_pixels(static_cast<std::size_t>(idx));
    });
}

std::size_t AppController::lru_capacity() const noexcept {
    return lazy_cache_.capacity();
}

void AppController::set_lru_capacity(std::size_t capacity) {
    lazy_cache_.set_capacity(capacity, [this](int idx) {
        library_->release_entry_pixels(static_cast<std::size_t>(idx));
    });
    diff_->mark_dirty();
}

std::size_t AppController::cpu_cache_budget() const noexcept {
    return lazy_cache_.byte_budget();
}

void AppController::set_cpu_cache_budget(std::size_t bytes) {
    lazy_cache_.set_byte_budget(bytes, [this](int idx) {
        library_->release_entry_pixels(static_cast<std::size_t>(idx));
    });
    diff_->mark_dirty();
}

std::size_t AppController::frame_cache_budget() const noexcept {
    return frame_cache_budget_;
}

void AppController::set_frame_cache_budget(std::size_t bytes) {
    frame_cache_budget_ = bytes;
#ifdef IDIFF_HAVE_FFMPEG
    VideoDecoder::set_frame_cache_budget(bytes);
#endif
}

namespace {

// Build the comparison key for an entry given the current comparison
// config state.  Two namespaces ("config:" / "file:") so a session
// that mixes a config load with a later flat load never collides.
// In file namespace, the key body follows the controller's group_mode_
// (filename stem for ByName, parent directory for ByFolder).
std::string compute_comparison_key(const idiff::ImageEntry& entry,
                                   const idiff::ComparisonConfigService& cfg,
                                   idiff::GroupMode mode) {
    if (cfg.has_config()) {
        int idx = cfg.current_index();
        if (idx < 0) return {};
        const auto& groups = cfg.config().groups;
        if (idx >= static_cast<int>(groups.size())) return {};
        const auto& name = groups[idx].name;
        if (!name.empty()) return "config:" + name;
        return "config:#" + std::to_string(idx);
    }
    return "file:" + group_key_for_entry(entry, mode);
}

} // namespace

std::string AppController::comparison_key_of(int index) const {
    const int n = static_cast<int>(library_->all().size());
    if (index < 0 || index >= n) return {};
    return compute_comparison_key(library_->all()[index],
                                  *comparison_config_, group_mode_);
}

std::vector<AppController::ComparisonView>
AppController::list_comparisons() const {
    std::vector<ComparisonView> result;
    const auto& entries = library_->all();

    if (comparison_config_->has_config()) {
        const auto& groups = comparison_config_->config().groups;
        const int current = comparison_config_->current_index();
        result.reserve(groups.size());
        for (std::size_t i = 0; i < groups.size(); ++i) {
            ComparisonView cv;
            const auto& name = groups[i].name;
            if (!name.empty()) {
                cv.key = "config:" + name;
                cv.name = name;
            } else {
                cv.key = "config:#" + std::to_string(i);
                cv.name = "Group " + std::to_string(i + 1);
            }
            cv.current = (static_cast<int>(i) == current);
            // Only the resident comparison has loaded entries.  The
            // rest stay empty -- callers can still
            // set_comparison_reference() for them by key, the mapping
            // is applied on next switch.
            if (cv.current) {
                for (int j = 0; j < static_cast<int>(entries.size()); ++j) {
                    cv.entries.push_back(j);
                }
            }
            result.push_back(std::move(cv));
        }
        return result;
    }

    // Filename-stem comparisons.  Build them in insertion order so
    // the output is stable across calls.  The key body follows
    // group_mode_ (stem for ByName, directory for ByFolder).
    std::unordered_map<std::string, std::size_t> key_to_idx;
    for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
        std::string body = group_key_for_entry(entries[i], group_mode_);
        std::string key = "file:" + body;
        auto it = key_to_idx.find(key);
        if (it == key_to_idx.end()) {
            key_to_idx[key] = result.size();
            ComparisonView cv;
            cv.key = std::move(key);
            cv.name = std::move(body);
            cv.current = true;
            cv.entries.push_back(i);
            result.push_back(std::move(cv));
        } else {
            result[it->second].entries.push_back(i);
        }
    }
    return result;
}

bool AppController::set_comparison_reference(const std::string& key,
                                             const std::string& path) {
    if (key.empty()) return false;
    if (path.empty()) {
        comparison_reference_.erase(key);
    } else {
        comparison_reference_[key] = path;
    }
    // If the modified key matches the currently active comparison,
    // apply immediately so the GUI reflects the new reference without
    // waiting for a comparison switch.
    apply_comparison_reference();
    return true;
}

void AppController::apply_comparison_reference() {
    const auto& sel = selection_->indices();
    if (sel.empty()) return;

    const auto& entries = library_->all();
    // A pair can span visual groups. Its reference identifies the group.
    int probe = *sel.begin();
    if (pairwise_mode_) get_ref_index(probe);
    if (probe < 0 || probe >= static_cast<int>(entries.size())) return;
    std::string key = compute_comparison_key(entries[probe],
                                             *comparison_config_,
                                             group_mode_);
    if (key.empty()) return;

    auto it = comparison_reference_.find(key);
    if (it == comparison_reference_.end()) return;
    const std::string& path = it->second;

    for (int idx : sel) {
        if (idx < 0 || idx >= static_cast<int>(entries.size())) continue;
        if (entries[idx].path == path) {
            selection_->set_reference(idx);
            diff_->mark_dirty();
            return;
        }
    }
    // Path not present in current selection.  Leave the implicit
    // reference (smallest index) in place; the recorded mapping is
    // kept for the next comparison switch.
}

void AppController::remove_entry(int index) {
    const int n = static_cast<int>(library_->all().size());
    if (index < 0 || index >= n) return;

    // The library destroys the entry's texture via ITextureUploader
    // and returns a remap so we can fix up selection indices.
    const auto& removed = library_->at(index);
    comparison_config_->set_tags(removed.config_item, removed.tags);
    auto remap = library_->remove(static_cast<std::size_t>(index));
    selection_->apply_remap(remap);
    lazy_cache_.apply_remap(remap);

    compute_display_labels();
    sync_playback_fps_from_sources();
    diff_->mark_dirty();
    on_selection_changed();
}

void AppController::sync_entries_to_timeline() {
    std::string status_buf;
    if (timeline_->sync_to(library_->all(), status_buf)) {
        diff_->mark_dirty();
    }
    // sync_to() only writes to out_status on a per-frame read failure.
    // Use append so the message decorates whatever prior text the
    // status bar was showing (matching the previous in-place behaviour
    // when state_->status_text was passed directly).
    if (!status_buf.empty()) {
        status_reporter_->append_status(status_buf);
    }
    // Promote every multi-frame entry that decoded this tick to the
    // front of the LRU so the next eviction sweep (fired on selection
    // change) leaves them alone while the user is actively scrubbing.
    // Selected entries are skipped by touch_lazy itself.
    for (std::size_t i = 0; i < library_->all().size(); ++i) {
        const auto& e = library_->all()[i];
        if (e.image_decoded && e.image && e.source &&
            e.source->frame_count() > 1) {
            touch_lazy(static_cast<int>(i));
        }
    }
}

void AppController::sync_playback_fps_from_sources() {
    // Entries are library-ordered, so the first timed source is also
    // the one the timeline slider is anchored on.  Sources without
    // timing metadata (stills, raw YUV) report 0 and are skipped: a
    // later GIF or video in the same library still gets to set the
    // rate.  When nothing reports a rate the timeline keeps whatever
    // it has, so a manual edit is not discarded by an unrelated load.
    for (const auto& entry : library_->all()) {
        if (!entry.source || entry.source->frame_count() <= 1) continue;
        const double fps = entry.source->frame_rate();
        if (fps > 0.0) {
            timeline_->set_playback_fps(fps);
            return;
        }
    }
}

void AppController::preview_entries_to_timeline() {
    timeline_->preview_to(library_->all());
    // Same LRU promotion as sync_entries_to_timeline: keep scrubbed
    // entries resident while the user is dragging the slider.
    for (std::size_t i = 0; i < library_->all().size(); ++i) {
        const auto& e = library_->all()[i];
        if (e.image_decoded && e.image && e.source &&
            e.source->frame_count() > 1) {
            touch_lazy(static_cast<int>(i));
        }
    }
}

LoaderBackend AppController::loader_backend() const noexcept {
    return loader_backend_;
}

void AppController::set_loader_backend(LoaderBackend backend) noexcept {
    loader_backend_ = backend;
}

namespace {

// Build the right MediaSource for `path`.  A known video container
// extension goes through the FFmpeg-backed VideoFileSource; animated
// GIFs use a Magick++ coalescing source when FFmpeg is unavailable.
// Everything else becomes a still-image ImageFileSource.
//
// On success returns an opened source.  On failure returns nullptr
// and writes the error the attempted backend reported.
//
// Pixels are NOT decoded here -- the caller decodes on demand via
// source->read_frame() (lazy-load).  For ImageFileSource the file
// is not even opened at this point; a stale or unreadable file is
// detected only when the entry enters the selection and
// ensure_decoded() runs.  VideoFileSource opens the container in
// its constructor (is_valid() reports open failure here), but no
// frame is decoded.
std::unique_ptr<idiff::MediaSource>
open_media_source(const std::string& path,
                   idiff::LoaderBackend backend,
                   std::string& out_error) {
#ifdef IDIFF_HAVE_FFMPEG
    // Files with a known video container extension always go straight
    // to the video pipeline -- no point in burning two failed image
    // decode passes first.
    if (idiff::is_video_file_extension(path)) {
        auto vsrc = std::make_unique<idiff::VideoFileSource>(path);
        if (vsrc->is_valid()) return vsrc;
        // A GIF that libav cannot demux still opens as a single-frame
        // image through the loaders that handled it before GIFs were
        // routed to the video pipeline.
        if (!idiff::is_gif_extension(path)) {
            out_error = vsrc->last_error();
            return nullptr;
        }
    }
#endif

#if defined(IDIFF_HAVE_MAGICK) && !defined(IDIFF_HAVE_FFMPEG)
    // FFmpeg handles GIF animation when it is available.  Without it,
    // Magick++ coalescing still exposes every frame instead of
    // silently showing only the first one.
    if (idiff::is_gif_extension(path)) {
        auto gsrc = std::make_unique<idiff::GifMagickSource>(path);
        if (!gsrc->is_valid()) {
            out_error = gsrc->last_error();
            return nullptr;
        }
        return gsrc;
    }
#endif

    // Try the still-image loaders.  ImageFileSource defers the actual
    // decode to read_frame(), but is_valid() cheaply checks the file
    // exists so non-existent paths are reported at load time.  Format
    // errors surface later when ensure_decoded() runs.
    auto isrc = std::make_unique<idiff::ImageFileSource>(path, backend);
    if (!isrc->is_valid()) {
        out_error = "file not found or not readable: " + path;
        return nullptr;
    }
    return isrc;
}

} // namespace

namespace {

// Recreate the MediaSource for an entry from its on-disk path so the
// decoder re-opens the file (picking up new content after an external
// mv or overwrite).  On success the entry's source is replaced and
// the function returns true; on failure the previous source is left
// intact and the function returns false.  Does NOT decode pixels.
bool reopen_source(idiff::ImageEntry& entry, idiff::LoaderBackend backend) {
    std::string err;
    auto source = open_media_source(entry.path, backend, err);
    if (!source) return false;
    entry.source = std::move(source);
    return true;
}

} // namespace

void AppController::reload_all_images() {
    auto& entries = library_->all();
    if (entries.empty()) return;

    int reloaded = 0;
    int failed = 0;
    std::string last_fail;
    std::string failure_details;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto& entry = entries[i];
        if (reopen_source(entry, loader_backend_)) {
            // Drop any previously decoded pixels and the GPU texture;
            // the next time this entry enters the selection,
            // ensure_decoded() will re-decode from the new source.
            library_->release_entry_pixels(i);
            entry.texture_dirty = true;
            ++reloaded;
        } else {
            ++failed;
            std::string err = entry.source ? entry.source->last_error()
                                           : "no source";
            last_fail = entry.filename + " (" + err + ")";
            if (!failure_details.empty()) failure_details += "\n";
            failure_details += entry.filename + "\n  " + err;
        }
    }
    diff_->mark_dirty();
    sync_playback_fps_from_sources();

    const char* name = ImageLoader::backend_name(loader_backend_);
    std::string status;
    if (failed == 0) {
        status = "Reloaded " + std::to_string(reloaded)
               + " image(s) via " + name;
    } else {
        status = "Reloaded " + std::to_string(reloaded) + " via " + name
               + ", " + std::to_string(failed) + " failed: " + last_fail;
    }
    status_reporter_->set_status(status);

    // Status-bar text is easy to miss, especially when several
    // entries failed and only the last one fits.  Raise a modal so
    // the user actually notices and sees every failure at once.
    if (failed > 0) {
        status_reporter_->show_error("Reload failed", failure_details);
    }
}

void AppController::reload_entry(int index) {
    const int n = static_cast<int>(library_->all().size());
    if (index < 0 || index >= n) return;

    auto& entry = library_->all()[index];
    if (reopen_source(entry, loader_backend_)) {
        library_->release_entry_pixels(static_cast<std::size_t>(index));
        entry.texture_dirty = true;
        diff_->mark_dirty();
        sync_playback_fps_from_sources();
    } else {
        std::string err = entry.source ? entry.source->last_error()
                                       : "no source";
        status_reporter_->set_status("Reload failed: " + entry.filename
                                     + " (" + err + ")");
        status_reporter_->show_error("Reload failed",
                                     entry.filename + "\n  " + err);
    }
}

int AppController::reload_entries_by_path(
        const std::vector<std::string>& paths) {
    auto& entries = library_->all();
    int reloaded = 0;
    for (const auto& path : paths) {
        for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
            if (entries[i].path != path) continue;
            if (reopen_source(entries[i], loader_backend_)) {
                library_->release_entry_pixels(static_cast<std::size_t>(i));
                entries[i].texture_dirty = true;
                ++reloaded;
            }
            // No break: duplicate_entry() can create several entries
            // that share one path, and each holds its own decoder.
        }
    }
    if (reloaded > 0) {
        diff_->mark_dirty();
        sync_playback_fps_from_sources();
        status_reporter_->set_status(
            "Reloaded " + std::to_string(reloaded) + " changed file(s)");
    }
    return reloaded;
}

AppController::LoadImagesResult
AppController::load_images(const std::vector<std::string>& paths,
                           bool first_load_auto_select,
                           const std::vector<ComparisonGroupEntry>* config_entries) {
    LoadImagesResult result;

    // Detect "first load" before any append so a later auto-select
    // does not clobber the user's existing picks on subsequent
    // append-style calls.
    const bool was_empty = library_->all().empty();

    // Collect every failed path so we can raise a single modal at
    // the end.  The status bar already gets a per-file note via
    // set_status() below, but that text is trivial to miss when the
    // user picked a batch and walked away.
    struct LoadFailure {
        std::string path;
        std::string error;
    };
    std::vector<LoadFailure> failures;

    for (std::size_t path_idx = 0; path_idx < paths.size(); ++path_idx) {
        const auto& path = paths[path_idx];
        // Configs can reference the same path with distinct labels and tags.
        // For ordinary media, if this path is already loaded, refresh the
        // existing entry instead of appending a duplicate.
        bool found_existing = false;
        for (std::size_t i = 0; !config_entries && i < library_->all().size(); ++i) {
            auto& existing = library_->all()[i];
            if (existing.path != path) continue;
            if (auto* ifs = dynamic_cast<ImageFileSource*>(
                    existing.source.get())) {
                ifs->set_preferred_backend(loader_backend_);
            }
            // Re-open the source so the decoder picks up on-disk
            // changes, then drop any previously decoded pixels.
            // The next time this entry enters the selection,
            // ensure_decoded() re-decodes from the new source.
            std::string err;
            auto source = open_media_source(path, loader_backend_, err);
            if (source) {
                existing.source = std::move(source);
                library_->release_entry_pixels(i);
                existing.texture_dirty = true;
                status_reporter_->set_status("Refreshed: " + path);
            }
            found_existing = true;
            break;
        }
        if (found_existing) continue;

        // Open the file through whichever backend recognises it.
        // open_media_source picks VideoFileSource for known video
        // extensions, otherwise ImageFileSource.  Pixels are not
        // decoded here -- the entry is added with no resident image
        // and ensure_decoded() fetches it on demand when the entry
        // enters the selection.
        std::string open_err;
        auto source = open_media_source(path, loader_backend_, open_err);
        if (!source) {
            status_reporter_->set_status("Failed to load: " + path
                                         + " (" + open_err + ")");
            LOG_WARN("load_images failed: %s (%s)",
                     path.c_str(), open_err.c_str());
            failures.push_back({path, open_err});
            continue;
        }

        {
            ImageEntry entry;
            entry.path = path;
            auto sep = path.find_last_of("/\\");
            entry.filename = (sep != std::string::npos) ? path.substr(sep + 1)
                                                        : path;
            entry.display_label = entry.filename;
            if (config_entries) {
                const auto& source = config_entries->at(path_idx);
                entry.config_item = source.item_index;
                if (!source.display_label.empty()) {
                    entry.display_label = source.display_label;
                    entry.label_custom = true;
                }
            }
            // Show frame count for multi-frame sources (video files).
            // Stored in label_suffix so compute_display_labels() can
            // rebuild the path-derived label without losing it.
            if (source->frame_count() > 1) {
                entry.label_suffix = " (" + std::to_string(source->frame_count())
                                     + " frames)";
            }
            entry.source = std::move(source);
            // image, display_image, texture all default-constructed
            // (nullptr).  cached_info is default-constructed (dims=0)
            // and gets populated on the first ensure_decoded() call.
            entry.texture_dirty = true;

            library_->add(std::move(entry));
            status_reporter_->set_status("Loaded: " + path);
#if !defined(IDIFF_HAVE_FFMPEG) && !defined(IDIFF_HAVE_MAGICK)
            if (idiff::is_gif_extension(path)) {
                status_reporter_->set_status(
                    "GIF animation requires FFmpeg or ImageMagick; "
                    "showing first frame only: " + path);
            }
#endif
        }
    }

    sort_entries_by_name();
    compute_display_labels();
    sync_playback_fps_from_sources();
    diff_->mark_dirty();

    if (!failures.empty()) {
        std::string body;
        for (const auto& f : failures) {
            if (!body.empty()) body += "\n\n";
            body += f.path + "\n  " + f.error;
        }
        const std::string title = failures.size() == 1
            ? std::string("Failed to load image")
            : ("Failed to load " + std::to_string(failures.size())
               + " images");
        status_reporter_->show_error(title, body);
    }

    // First-load convenience: pick the first up-to-two entries as A
    // and B and flag them for texture refresh.  The viewport mode
    // change (Overlay) is left to the caller because it lives in
    // the UI layer.  Callers that manage the selection themselves
    // (comparison-group switching) pass first_load_auto_select =
    // false and own this step.
    if (first_load_auto_select && was_empty && !library_->all().empty()) {
        selection_->clear();
        const int n = static_cast<int>(library_->all().size());
        const int pick = std::min(2, n);
        for (int i = 0; i < pick; ++i) selection_->insert(i);
        for (int s : selection_->indices()) {
            if (s >= 0 && s < n) {
                library_->all()[s].texture_dirty = true;
            }
        }
        diff_->mark_dirty();
        on_selection_changed();
        result.did_first_load_select = true;
    }

    // Whenever the selection changed (first-load auto-select OR an
    // append-style call that didn't change selection at all), make
    // sure the active comparison's recorded reference is honoured.
    // Cheap when no rule is recorded for the active comparison.
    if (!pairwise_mode_ || was_empty) apply_comparison_reference();

    return result;
}

int AppController::duplicate_entry(int index, int frame_offset,
                                   std::string* out_error) {
    auto fail = [out_error](const std::string& reason) -> int {
        if (out_error) *out_error = reason;
        return -1;
    };

    auto& entries = library_->all();
    if (index < 0 || index >= static_cast<int>(entries.size())) {
        return fail("entry index out of range");
    }
    if (!entries[index].source ||
        entries[index].source->frame_count() <= 1) {
        return fail("source has only one frame; nothing to compare");
    }

    const std::string path = entries[index].path;
    std::string err;
    auto source = open_media_source(path, loader_backend_, err);
    if (!source) {
        return fail(err.empty() ? "source cannot be re-opened" : err);
    }
    // The original entry can be multi-frame through a source that
    // open_media_source() cannot rebuild -- a raw YUV stream opened
    // through the parameter dialog, or a GIF that fell back to a
    // still when libav could not demux it.  Reject a re-open that
    // lost the frames instead of appending a broken single-frame
    // entry and reporting success.
    if (source->frame_count() <= 1) {
        return fail("source cannot be re-opened as a multi-frame source");
    }

    ImageEntry entry;
    entry.path = path;
    entry.remote_source = entries[index].remote_source;
    auto sep = path.find_last_of("/\\");
    entry.filename = (sep != std::string::npos) ? path.substr(sep + 1)
                                                : path;
    entry.display_label = entry.filename;
    // Two entries now share one path, so give the duplicate its own
    // label suffix; compute_display_labels() cannot otherwise tell
    // them apart.
    entry.label_suffix = " (frame offset " + std::to_string(frame_offset)
                       + ", " + std::to_string(source->frame_count())
                       + " frames)";
    entry.source = std::move(source);
    entry.frame_offset = frame_offset;
    entry.texture_dirty = true;

    library_->add(std::move(entry));
    compute_display_labels();
    sync_playback_fps_from_sources();
    // Decode the pair at the current timeline position.  Without this,
    // both entries lazily decode frame 0 and the diff stays empty until
    // the user happens to step the timeline.
    sync_entries_to_timeline();
    diff_->mark_dirty();
    return static_cast<int>(library_->all().size()) - 1;
}

void AppController::remember_config_tags() {
    for (const auto& entry : library_->all())
        comparison_config_->set_tags(entry.config_item, entry.tags);
}

bool AppController::save_comparison_config(const std::string& path) {
    remember_config_tags();
    const auto error = comparison_config_->save(path);
    if (!error.empty()) {
        status_reporter_->set_status("Config save failed: " + error);
        return false;
    }
    status_reporter_->set_status("Saved config: " + comparison_config_->config().source_path);
    return true;
}

AppController::SwitchGroupResult
AppController::load_comparison_config(const std::string& path) {
    SwitchGroupResult result;
    auto load_result = comparison_config_->load(path);
    if (!load_result.ok) {
        status_reporter_->set_status(load_result.status_message);
        return result;
    }

    // Drop whatever was previously loaded so the user sees a clean
    // switch.  Only one group's worth of pixels is kept resident; the
    // group-switch path enforces the same invariant on subsequent
    // navigation.
    library_->clear();
    selection_->clear();
    lazy_cache_.clear();
    last_selection_.clear();
    diff_->clear();
    diff_->mark_dirty();
    // A fresh config is a new world.  Per-comparison references
    // recorded for the previous session would just be confusing dead
    // entries.
    comparison_reference_.clear();

    status_reporter_->set_status(load_result.status_message);

    if (comparison_config_->has_config()) {
        result = switch_to_comparison_group(0);
        // A fresh config is a genuine first load: report it so the
        // caller puts the viewport in Overlay mode.  Subsequent group
        // switches go through switch_to_comparison_group() directly
        // and never report this, keeping the user's viewport mode.
        if (!library_->all().empty()) {
            result.did_first_load_select = true;
        }
    }
    return result;
}

AppController::SwitchGroupResult
AppController::switch_to_comparison_group(int group_idx) {
    SwitchGroupResult result;
    if (group_idx == comparison_config_->current_index()) return result;

    // Carry the previous group's selection size over to the new one.
    // Recorded before the clear below: a 2-up Overlay comparison
    // stays 2-up and a full Split grid stays full after the switch,
    // instead of every group snapping back to the first-load default.
    const std::size_t prev_sel_count = selection_->indices().size();

    remember_config_tags();
    // Release the previous group's images first so we never hold two
    // groups' pixels in memory simultaneously.  This is the main
    // memory lever for configs with many large groups.
    library_->clear();
    selection_->clear();
    lazy_cache_.clear();
    last_selection_.clear();
    diff_->clear();
    diff_->mark_dirty();

    auto switch_result = comparison_config_->switch_to(group_idx);
    if (!switch_result.ok) {
        status_reporter_->set_status(switch_result.status_message);
        return result;
    }

    if (!switch_result.entries.empty()) {
        std::vector<std::string> local_paths;
        local_paths.reserve(switch_result.entries.size());
        for (const auto& e : switch_result.entries) {
            local_paths.push_back(e.local_path);
        }
        // Auto-select is handled below (selection carry-over), not by
        // load_images()'s first-load convenience: this call always
        // sees an empty library because of the clear() above, so the
        // convenience branch would fire on every group switch.
        load_images(local_paths, false, &switch_result.entries);
    }

    auto& entries = library_->all();
    for (auto& entry : entries) {
        if (entry.config_item < 0) continue;
        const auto& item = comparison_config_->config().groups[group_idx].items[entry.config_item];
        entry.tags = item.tags;
        entry.remote_source = item.url.find("://") != std::string::npos;
        // Keep the original file order until sorting is complete.
        if (entry.label_custom) {
            entry.filename = entry.display_label;
            entry.label_suffix.clear();
        }
    }

    // Selection carry-over with reference resolution.  The new group
    // selects as many entries as the previous selection held
    // (defaulting to the first two when nothing was selected) so the
    // viewport keeps showing the kind of comparison the user had
    // before the switch.  The group's recorded reference -- the
    // config item titled "原图" (the original / ground-truth image),
    // seeded on first visit, or an explicit mark-as-reference -- then
    // claims one of those slots instead of being appended on top, so
    // the selection size cannot ratchet upward across switches.
    {
        auto& entries = library_->all();
        const int n = static_cast<int>(entries.size());
        if (n > 0) {
            // Seed the per-group reference from the config convention
            // on first visit only: an explicit mark-as-reference for
            // this group (GUI or RPC) must survive group navigation,
            // so a revisit never overwrites it with 原图.
            std::string auto_ref;
            for (const auto& e : switch_result.entries) {
                if (e.display_label == "原图") {
                    auto_ref = e.local_path;
                    break;
                }
            }
            std::string key = comparison_key_of(0);
            if (!key.empty() && !auto_ref.empty() &&
                comparison_reference_.find(key) ==
                    comparison_reference_.end()) {
                comparison_reference_[key] = auto_ref;
            }

            // The recorded reference (automatic or explicit) claims a
            // carry-over slot when its path is resident; the generic
            // picks fill the remaining slots.
            int ref_idx = -1;
            if (!key.empty()) {
                auto it = comparison_reference_.find(key);
                if (it != comparison_reference_.end()) {
                    for (int i = 0; i < n; ++i) {
                        if (entries[static_cast<std::size_t>(i)].path ==
                            it->second) {
                            ref_idx = i;
                            break;
                        }
                    }
                }
            }

            const std::size_t want =
                (prev_sel_count == 0) ? 2 : prev_sel_count;
            const int pick = static_cast<int>(
                std::min<std::size_t>(want, static_cast<std::size_t>(n)));
            selection_->clear();
            if (ref_idx >= 0) selection_->insert(ref_idx);
            for (int i = 0; i < n && static_cast<int>(
                                    selection_->indices().size()) < pick;
                 ++i) {
                selection_->insert(i);
            }
            for (int s : selection_->indices()) {
                if (s >= 0 && s < n) {
                    entries[static_cast<std::size_t>(s)].texture_dirty = true;
                }
            }
            diff_->mark_dirty();
            on_selection_changed();
        }
    }

    status_reporter_->set_status(switch_result.status_message);
    // After load_images() has populated library + selection, apply
    // the per-comparison reference recorded for this config group
    // (if any).
    apply_comparison_reference();
    return result;
}

} // namespace idiff
