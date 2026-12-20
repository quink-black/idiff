#include "domain/comparison_config_service.h"

#include "util/logger.h"

#include <filesystem>
#include <utility>

namespace idiff {

namespace {

// Pull the human-friendly basename out of a URL.  Strips query and
// fragment, then keeps the segment after the last '/'.  Returns empty
// when nothing intelligible remains.
std::string url_basename(const std::string& url) {
    std::size_t end = url.size();
    if (auto q = url.find_first_of("?#"); q != std::string::npos) {
        end = q;
    }
    std::size_t slash = url.find_last_of('/', end ? end - 1 : 0);
    std::size_t beg = (slash == std::string::npos) ? 0 : slash + 1;
    if (beg >= end) return {};
    return url.substr(beg, end - beg);
}

} // namespace

ComparisonConfigService::ComparisonConfigService() = default;
ComparisonConfigService::~ComparisonConfigService() = default;

void ComparisonConfigService::set_cache_root_override(
        std::filesystem::path root) {
    cache_root_override_ = std::move(root);
}

LoadConfigResult ComparisonConfigService::load(const std::string& path) {
    LoadConfigResult result;

    ComparisonConfig cfg = load_comparison_config(path);
    if (!cfg.error.empty()) {
        result.ok = false;
        result.status_message = "Config: " + cfg.error;
        LOG_WARN("ComparisonConfigService::load: %s", cfg.error.c_str());
        return result;
    }

    // Local-first loading: resolve images from the JSON's own directory
    // (and a few ancestors) before any download, so a config whose
    // images were unpacked next to the JSON loads with zero network
    // access and no separate cache directory.  The cache root is the
    // JSON directory itself (or the test override) so any genuinely
    // remote URL still needing a download lands beside the JSON rather
    // than in ~/Downloads.
    // json_path is absolute so a config named without a directory still
    // has a parent to search for its images.
    std::error_code abs_ec;
    std::filesystem::path json_path = std::filesystem::absolute(path, abs_ec);
    if (abs_ec) json_path = path;
    std::filesystem::path cache_dir = cache_root_override_.empty()
        ? json_path.parent_path()
        : cache_root_override_;

    config_ = std::move(cfg);
    current_index_ = -1;
    url_cache_ = std::make_unique<UrlCache>(cache_dir);
    url_cache_->set_local_base(json_path.parent_path());

    // Register every URL up front so the cache can compute the
    // longest common prefix and keep the cache directory shallow.
    std::vector<std::string> all_urls;
    for (const auto& g : config_.groups) {
        for (const auto& it : g.items) {
            if (!it.url.empty()) all_urls.push_back(it.url);
        }
    }
    url_cache_->register_urls(all_urls);

    std::size_t total_items = 0;
    for (const auto& g : config_.groups) total_items += g.items.size();
    result.ok = true;
    result.status_message = "Loaded config: " +
        std::to_string(config_.groups.size()) + " group(s), " +
        std::to_string(total_items) + " image(s). Local root: " +
        cache_dir.string();
    LOG_INFO("ComparisonConfigService::load: %zu group(s), %zu item(s) at %s",
             config_.groups.size(), total_items, cache_dir.string().c_str());
    return result;
}

std::size_t ComparisonConfigService::group_count() const noexcept {
    return config_.groups.size();
}

int ComparisonConfigService::step_target(GroupStep step) const noexcept {
    if (current_index_ < 0) return -1;
    const int target = step == GroupStep::Next ? current_index_ + 1
                                               : current_index_ - 1;
    if (target < 0 || target >= static_cast<int>(config_.groups.size())) {
        return -1;
    }
    return target;
}

SwitchGroupResult ComparisonConfigService::switch_to(int group_idx) {
    SwitchGroupResult result;

    if (group_idx < 0 ||
        group_idx >= static_cast<int>(config_.groups.size())) {
        result.ok = false;
        result.status_message = "Invalid group index";
        LOG_WARN("ComparisonConfigService::switch_to: out-of-range index %d",
                 group_idx);
        return result;
    }
    if (group_idx == current_index_) {
        // No-op: already showing this group.  Caller must not waste a
        // library teardown / load_images() round-trip on this case.
        result.ok = false;
        result.status_message = "Group already active";
        return result;
    }
    if (!url_cache_) {
        result.ok = false;
        result.status_message = "No cache configured for comparison group";
        LOG_WARN("ComparisonConfigService::switch_to: url_cache_ is null");
        return result;
    }

    const auto& group = config_.groups[group_idx];
    result.requested = group.items.size();

    // Cancel the previous prefetch plan -- the neighbours of the
    // newly-selected group are what the user is most likely to visit
    // next, not the neighbours of the previous one.  In-flight workers
    // are allowed to finish; their results land in the cache and stay
    // reusable.
    url_cache_->cancel_pending_prefetches();

    // Schedule prefetches for neighbours within +/- kPrefetchRadius
    // groups of the target.  Lower priority values are served first;
    // we use the absolute offset as the priority so groups closest to
    // the selection win the queue.
    constexpr int kPrefetchRadius = 3;
    const int total = static_cast<int>(config_.groups.size());
    for (int off = 1; off <= kPrefetchRadius; ++off) {
        for (int sign : {+1, -1}) {
            int idx = group_idx + sign * off;
            if (idx < 0 || idx >= total) continue;
            const auto& g = config_.groups[idx];
            for (const auto& it : g.items) {
                if (!it.url.empty()) {
                    url_cache_->prefetch(it.url, off);
                }
            }
        }
    }

    // Foreground fetch: blocks per URL (or joins an in-flight
    // background prefetch).  Failed URLs are dropped from the entry
    // list but counted in result.failures.
    result.entries.reserve(group.items.size());
    for (std::size_t i = 0; i < group.items.size(); ++i) {
        const auto& item = group.items[i];
        auto path = url_cache_->fetch(item.url);
        if (path.empty()) {
            ++result.failures;
            result.last_error = url_cache_->last_error();
            continue;
        }
        result.entries.push_back({path.string(),
            item.title.empty() ? url_basename(item.url) : item.title,
            static_cast<int>(i)});
    }

    current_index_ = group_idx;

    std::string msg = "Group \"" + group.name + "\": loaded " +
        std::to_string(result.entries.size()) + "/" +
        std::to_string(result.requested) + " image(s)";
    if (result.failures > 0) {
        msg += " (" + std::to_string(result.failures) + " download failure";
        if (result.failures > 1) msg += "s";
        msg += ": " + result.last_error + ")";
    }
    result.status_message = std::move(msg);
    result.ok = true;

    LOG_INFO("ComparisonConfigService::switch_to: group %d ok %zu/%zu",
             group_idx, result.entries.size(), result.requested);
    return result;
}

void ComparisonConfigService::set_tags(int item, const ImageTags& tags) {
    if (current_index_ < 0 || item < 0) return;
    config_.groups.at(current_index_).items.at(item).tags = tags;
}

bool ComparisonConfigService::clear_tags(TagCategory category) {
    bool changed = false;
    for (auto& group : config_.groups)
        for (auto& item : group.items)
            changed |= item.tags.clear(category);
    return changed;
}

std::string ComparisonConfigService::save(const std::string& path) {
    return save_comparison_config(config_, path.empty() ? config_.source_path : path);
}

void ComparisonConfigService::clear() {
    config_ = ComparisonConfig{};
    current_index_ = -1;
    url_cache_.reset();
}

} // namespace idiff
