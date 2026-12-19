// Unit tests for ComparisonConfigService.
//
// The service parses a comparison-config JSON file, owns a per-config
// UrlCache, and resolves group switches into "local paths to load + how
// to label them".  These tests drive it end-to-end without ever
// invoking curl: every URL is pre-staged at the path UrlCache::path_for
// will resolve to, so fetch() always takes its fast (file-already-on-
// disk) path.
//
// Tests use file:// URLs so we don't depend on network connectivity.
//
// Coverage:
//   * load() rejects malformed JSON with ok=false and leaves state empty
//   * load() accepts a valid config and reports group/item counts
//   * switch_to() rejects out-of-range and no-op-when-already-current
//   * switch_to() returns ComparisonGroupEntry per fetched URL,
//     populated with display_label from item.title or URL basename
//   * switch_to() reports failures and last_error when an item is
//     missing on disk
//   * clear() drops config and url cache (has_config -> false)

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "domain/comparison_config_service.h"
#include "core/url_cache.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

using idiff::ComparisonConfigService;

namespace {

// Per-test scratch directory under the OS temp area.  Removed on
// destruction so back-to-back runs don't accumulate cache dirs.
class TempDir {
public:
    TempDir() {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<int> dist(0, 0x7fffffff);
        for (int i = 0; i < 16; ++i) {
            auto candidate = fs::temp_directory_path() /
                ("idiff_ccs_test_" + std::to_string(dist(gen)));
            std::error_code ec;
            if (fs::create_directories(candidate, ec)) {
                path_ = candidate;
                return;
            }
        }
        throw std::runtime_error("could not create temp directory");
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

void write_text(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << content;
}

// Stage a non-empty file at a URL's predicted cache path so
// UrlCache::fetch() takes the fast path and never spawns curl.
void stage_url(const idiff::UrlCache& cache, const std::string& url) {
    auto target = cache.path_for(url);
    write_text(target, "fake image bytes");
}

} // namespace

TEST_CASE("load: malformed JSON is rejected", "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "broken.json";
    write_text(json_path, "this is not JSON at all");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    auto result = svc.load(json_path.string());

    REQUIRE_FALSE(result.ok);
    REQUIRE_FALSE(result.status_message.empty());
    REQUIRE_FALSE(svc.has_config());
    REQUIRE(svc.group_count() == 0);
    REQUIRE(svc.current_index() == -1);
}

TEST_CASE("load: valid config reports counts and stays at index -1",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({
        "groups": [
            {"name": "g1", "items": [
                {"url": "file:///a.png", "title": "A"},
                {"url": "file:///b.png"}
            ]},
            {"name": "g2", "items": [
                {"url": "file:///c.png"}
            ]}
        ]
    })");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    auto result = svc.load(json_path.string());

    REQUIRE(result.ok);
    REQUIRE(svc.has_config());
    REQUIRE(svc.group_count() == 2);
    REQUIRE(svc.current_index() == -1);
    REQUIRE(svc.config().groups[0].name == "g1");
    REQUIRE(svc.config().groups[0].items.size() == 2);
    REQUIRE(svc.config().groups[1].items.size() == 1);
    REQUIRE(result.status_message.find("2 group") != std::string::npos);
    REQUIRE(result.status_message.find("3 image") != std::string::npos);
}

TEST_CASE("switch_to: out-of-range index is rejected",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [{"name": "g1", "items": [
        {"url": "file:///a.png"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);

    auto neg = svc.switch_to(-1);
    REQUIRE_FALSE(neg.ok);
    REQUIRE(svc.current_index() == -1);

    auto past = svc.switch_to(99);
    REQUIRE_FALSE(past.ok);
    REQUIRE(svc.current_index() == -1);
}

TEST_CASE("switch_to: no-op when index already current",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [{"name": "g1", "items": [
        {"url": "file:///a.png"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);
    stage_url(*svc.url_cache_for_test(), "file:///a.png");

    auto first = svc.switch_to(0);
    REQUIRE(first.ok);
    REQUIRE(svc.current_index() == 0);

    auto second = svc.switch_to(0);
    REQUIRE_FALSE(second.ok);  // no-op, not an error per se
    REQUIRE(second.entries.empty());
    REQUIRE(svc.current_index() == 0);
}

TEST_CASE("step_target: -1 until a group is active",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [
        {"name": "g1", "items": [{"url": "file:///a.png"}]},
        {"name": "g2", "items": [{"url": "file:///b.png"}]}
    ]})");

    ComparisonConfigService svc;
    REQUIRE(svc.step_target(idiff::GroupStep::Next) == -1);
    REQUIRE(svc.step_target(idiff::GroupStep::Previous) == -1);

    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);
    REQUIRE(svc.step_target(idiff::GroupStep::Next) == -1);
    REQUIRE(svc.step_target(idiff::GroupStep::Previous) == -1);
}

TEST_CASE("step_target: moves by one and stops at both ends",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [
        {"name": "g1", "items": [{"url": "file:///a.png"}]},
        {"name": "g2", "items": [{"url": "file:///b.png"}]},
        {"name": "g3", "items": [{"url": "file:///c.png"}]}
    ]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);
    for (const char* u : {"file:///a.png", "file:///b.png", "file:///c.png"}) {
        stage_url(*svc.url_cache_for_test(), u);
    }

    REQUIRE(svc.switch_to(0).ok);
    REQUIRE(svc.step_target(idiff::GroupStep::Previous) == -1);
    REQUIRE(svc.step_target(idiff::GroupStep::Next) == 1);

    REQUIRE(svc.switch_to(1).ok);
    REQUIRE(svc.step_target(idiff::GroupStep::Previous) == 0);
    REQUIRE(svc.step_target(idiff::GroupStep::Next) == 2);

    REQUIRE(svc.switch_to(2).ok);
    REQUIRE(svc.step_target(idiff::GroupStep::Previous) == 1);
    REQUIRE(svc.step_target(idiff::GroupStep::Next) == -1);
}

TEST_CASE("switch_to: returns local paths and labels for fetched items",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [{"name": "g1", "items": [
        {"url": "file:///dir/a.png", "title": "Image A"},
        {"url": "file:///dir/b.png"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);

    auto* cache = svc.url_cache_for_test();
    REQUIRE(cache != nullptr);
    stage_url(*cache, "file:///dir/a.png");
    stage_url(*cache, "file:///dir/b.png");

    auto result = svc.switch_to(0);

    REQUIRE(result.ok);
    REQUIRE(result.requested == 2);
    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 2);
    REQUIRE(svc.current_index() == 0);

    // Per-item label: explicit title wins; absent title falls back to
    // the URL basename ("b.png") instead of being left empty.
    bool saw_title = false;
    bool saw_basename = false;
    for (const auto& e : result.entries) {
        REQUIRE_FALSE(e.local_path.empty());
        if (e.display_label == "Image A") saw_title = true;
        if (e.display_label == "b.png") saw_basename = true;
    }
    REQUIRE(saw_title);
    REQUIRE(saw_basename);
}

TEST_CASE("switch_to: missing items are reported as failures",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [{"name": "g1", "items": [
        {"url": "file:///dir/present.png"},
        {"url": "file:///dir/missing.png"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);
    stage_url(*svc.url_cache_for_test(), "file:///dir/present.png");
    // Intentionally do NOT stage missing.png so curl fails.

    auto result = svc.switch_to(0);

    REQUIRE(result.requested == 2);
    REQUIRE(result.failures == 1);
    REQUIRE(result.entries.size() == 1);
    REQUIRE_FALSE(result.last_error.empty());
}

TEST_CASE("load: resolves images from local JSON dir (no download)",
          "[comparison_config_service]") {
    // Mirrors the real layout: the JSON lives one level inside the tree
    // that mirrors the URL path (the URL carries an extra "sr/" segment
    // matching the JSON's own folder name).  A local copy must be found
    // by walking up to an ancestor of the JSON directory, and no curl /
    // cache directory is involved.
    TempDir tmp;
    auto json_dir = tmp.path() / "sr";
    auto json_path = json_dir / "compare.json";
    // Local image sits under json_dir (the extra "sr/" in the URL is the
    // JSON's own folder name).  The ancestor base (tmp) + URL suffix
    // "sr/src/g1/a.png" resolves to tmp/sr/src/g1/a.png == json_dir/src/g1/a.png.
    auto local_image = json_dir / "src" / "g1" / "a.png";
    write_text(json_path, R"({"groups": [{"name": "g1", "items": [
        {"url": "https://host.example.com/sr/src/g1/a.png", "title": "A"}
    ]}]})");
    write_text(local_image, "real image bytes");

    ComparisonConfigService svc;
    // No cache-root override: load() should default to the JSON's own
    // directory and resolve the local file, not create an idiff_cache_*
    // directory under Downloads.
    REQUIRE(svc.load(json_path.string()).ok);
    REQUIRE(svc.has_config());

    auto result = svc.switch_to(0);

    REQUIRE(result.ok);
    REQUIRE(result.requested == 1);
    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 1);
    REQUIRE_FALSE(result.entries.empty());
    // The returned local path must be the on-disk file, not a download
    // cache path.
    REQUIRE(result.entries[0].local_path == local_image.string());
    REQUIRE(result.entries[0].display_label == "A");
}

TEST_CASE("load: relative paths resolve against the JSON directory",
          "[comparison_config_service]") {
    // Every item shares the first path segment ("out"), which is the
    // case where treating that segment as a host used to drop it.
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    auto img_a = tmp.path() / "out" / "a.png";
    auto img_b = tmp.path() / "out" / "b.png";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "out/a.png", "title": "A"},
        {"url": "out/b.png", "title": "B"}
    ]}]})");
    write_text(img_a, "a bytes");
    write_text(img_b, "b bytes");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.ok);
    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 2);
    REQUIRE(result.entries[0].local_path == img_a.string());
    REQUIRE(result.entries[1].local_path == img_b.string());
    REQUIRE(result.entries[0].display_label == "A");
}

TEST_CASE("load: relative paths nest and may start with ./",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    auto img_a = tmp.path() / "x" / "deep" / "1.png";
    auto img_b = tmp.path() / "y" / "1.png";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "x/deep/1.png", "title": "A"},
        {"url": "./y/1.png", "title": "B"}
    ]}]})");
    write_text(img_a, "a bytes");
    write_text(img_b, "b bytes");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.ok);
    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 2);
    REQUIRE(result.entries[0].local_path == img_a.string());
    REQUIRE(result.entries[1].local_path == img_b.string());
}

TEST_CASE("load: a missing relative path is a failure, not a download",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    write_text(tmp.path() / "out" / "a.png", "a bytes");
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "out/a.png", "title": "A"},
        {"url": "gone/missing.png", "title": "M"}
    ]}]})");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.ok);
    REQUIRE(result.requested == 2);
    REQUIRE(result.entries.size() == 1);
    REQUIRE(result.failures == 1);
    // A scheme-less string is never downloaded: no cache directory is
    // created beside the JSON and the error names the missing file.
    REQUIRE_FALSE(fs::exists(tmp.path() / "gone"));
    REQUIRE(result.last_error.find("not found") != std::string::npos);
}

TEST_CASE("load: a config named without a directory resolves from the cwd",
          "[comparison_config_service]") {
    TempDir tmp;
    write_text(tmp.path() / "compare.json", R"({"groups": [{"name": "g",
        "items": [{"url": "out/a.png", "title": "A"}]}]})");
    write_text(tmp.path() / "out" / "a.png", "a bytes");

    struct CwdGuard {
        fs::path saved = fs::current_path();
        ~CwdGuard() { std::error_code ec; fs::current_path(saved, ec); }
    } guard;
    fs::current_path(tmp.path());

    ComparisonConfigService svc;
    REQUIRE(svc.load("compare.json").ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 1);
    REQUIRE(fs::path(result.entries[0].local_path).is_absolute());
    REQUIRE(fs::equivalent(result.entries[0].local_path,
                           tmp.path() / "out" / "a.png"));
}

TEST_CASE("load: relative paths are literal file names",
          "[comparison_config_service]") {
    // '%' and '#' are ordinary characters in a path; only a URL gives
    // them escape and fragment meaning.
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    auto img_a = tmp.path() / "set" / "100%20crop.png";
    auto img_b = tmp.path() / "set" / "img#1.png";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "set/100%20crop.png", "title": "A"},
        {"url": "set/img#1.png", "title": "B"}
    ]}]})");
    write_text(img_a, "a bytes");
    write_text(img_b, "b bytes");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 2);
    REQUIRE(result.entries[0].local_path == img_a.string());
    REQUIRE(result.entries[1].local_path == img_b.string());
}

TEST_CASE("load: relative paths never match a renamed sibling",
          "[comparison_config_service]") {
    // A path segment is used as written, so a sibling whose name only
    // matches after the URL sanitizer rewrote a character must never
    // stand in for the file the path names.  The sanitizer rewrites
    // '<', '>', ':', '"', '\\', '|', '?', '*', '/', every control
    // character and DEL (0x7F); of those DEL is the only one every
    // platform accepts in a file name, so the real file carries it and
    // "a_b.png" is the name sanitizing would produce.
    TempDir tmp;
    const std::string del = "\x7F";
    auto json_path = tmp.path() / "sub" / "compare.json";
    auto real = tmp.path() / "sub" / "set" / ("a" + del + "b.png");
    auto decoy = tmp.path() / "sub" / "set" / "a_b.png";
    // The URL is spliced in because a raw string literal cannot carry
    // the DEL byte.
    write_text(json_path,
               R"({"groups": [{"name": "g", "items": [
        {"url": "set/a)" + del + R"(b.png", "title": "Q"}
    ]}]})");
    write_text(real, "real bytes");
    write_text(decoy, "decoy bytes");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.failures == 0);
    REQUIRE(result.entries.size() == 1);
    REQUIRE(result.entries[0].local_path == real.string());
}

TEST_CASE("load: a question mark belongs to the file name",
          "[comparison_config_service]") {
    // '?' delimits a query in a URL and is rewritten to '_' by the URL
    // sanitizer; in a path it is an ordinary character.  Windows cannot
    // create a file whose name contains '?', so there the path has to
    // fail rather than fall back to the name a query split or a
    // sanitized segment would produce.
    TempDir tmp;
    auto json_path = tmp.path() / "sub" / "compare.json";
    auto real = tmp.path() / "sub" / "set" / "a?b.png";
    auto stripped = tmp.path() / "sub" / "set" / "a.png";
    auto sanitized = tmp.path() / "sub" / "set" / "a_b.png";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "set/a?b.png", "title": "Q"}
    ]}]})");
    write_text(real, "real bytes");
    write_text(stripped, "query-stripped bytes");
    write_text(sanitized, "sanitized bytes");

    std::error_code ec;
    const bool real_exists = fs::is_regular_file(real, ec);

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.entries.size() == (real_exists ? 1u : 0u));
    REQUIRE(result.failures == (real_exists ? 0u : 1u));
    for (const auto& entry : result.entries) {
        REQUIRE(fs::path(entry.local_path) != stripped);
        REQUIRE(fs::path(entry.local_path) != sanitized);
    }
}

TEST_CASE("load: a relative path cannot leave the JSON directory",
          "[comparison_config_service]") {
    // The JSON sits three directories deep so that every escape lands
    // inside the temp dir on both platforms: "../outside.png" reaches
    // <tmp>/a/b/outside.png, and "..\..\outside.png" read with
    // backslashes as separators reaches <tmp>/a/outside.png.
    TempDir tmp;
    auto json_path = tmp.path() / "a" / "b" / "sub" / "compare.json";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "../outside.png", "title": "U"},
        {"url": "..\\..\\outside.png", "title": "W"},
        {"url": "C:/outside.png", "title": "D"}
    ]}]})");
    write_text(tmp.path() / "a" / "b" / "outside.png", "decoy");
    write_text(tmp.path() / "a" / "outside.png", "decoy");
#ifndef _WIN32
    // POSIX treats a backslash and a drive prefix as ordinary name
    // characters, so these decoys exist under the names the URLs carry.
    // Windows resolves both to paths outside the temp dir and cannot
    // stage them.
    write_text(tmp.path() / "a" / "b" / "sub" / "..\\..\\outside.png", "decoy");
    write_text(tmp.path() / "a" / "b" / "sub" / "C:" / "outside.png", "decoy");
#endif

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.entries.empty());
    REQUIRE(result.failures == 3);
}

TEST_CASE("load: an encoded slash cannot leave the JSON directory",
          "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "sub" / "compare.json";
    write_text(tmp.path() / "outside.png", "outside bytes");
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "..%2Foutside.png", "title": "O"}
    ]}]})");

    ComparisonConfigService svc;
    REQUIRE(svc.load(json_path.string()).ok);
    auto result = svc.switch_to(0);

    REQUIRE(result.entries.empty());
    REQUIRE(result.failures == 1);
}

TEST_CASE("clear: drops config and cache", "[comparison_config_service]") {
    TempDir tmp;
    auto json_path = tmp.path() / "ok.json";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "file:///a.png"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path());
    REQUIRE(svc.load(json_path.string()).ok);
    REQUIRE(svc.has_config());
    REQUIRE(svc.url_cache_for_test() != nullptr);

    svc.clear();

    REQUIRE_FALSE(svc.has_config());
    REQUIRE(svc.group_count() == 0);
    REQUIRE(svc.current_index() == -1);
    REQUIRE(svc.url_cache_for_test() == nullptr);
}

TEST_CASE("load: absent local file falls through to cache path",
          "[comparison_config_service]") {
    // When no local file matches the URL, path_for() must return a
    // cache-root-based path so the caller can download into it.
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "https://host.example.com/img/x.png", "title": "X"}
    ]}]})");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path() / "cache");
    REQUIRE(svc.load(json_path.string()).ok);

    // The image does not exist locally, so path_for() should return
    // a path under the cache root, not under json_dir.
    auto* cache = svc.url_cache_for_test();
    REQUIRE(cache);
    auto resolved = cache->path_for("https://host.example.com/img/x.png");
    // The resolved path must be under the cache root, not under
    // json_dir's parent (the ancestor-walk base).
    REQUIRE(resolved.string().find("cache") != std::string::npos);
}

TEST_CASE("load: empty local base disables local resolution",
          "[comparison_config_service]") {
    // After set_local_base(""), local_candidate must return empty so
    // path_for() falls through to the download path.
    TempDir tmp;
    auto json_path = tmp.path() / "compare.json";
    auto local_image = tmp.path() / "img" / "y.png";
    write_text(json_path, R"({"groups": [{"name": "g", "items": [
        {"url": "https://host.example.com/img/y.png", "title": "Y"}
    ]}]})");
    write_text(local_image, "bytes");

    ComparisonConfigService svc;
    svc.set_cache_root_override(tmp.path() / "cache");
    REQUIRE(svc.load(json_path.string()).ok);

    auto* cache = svc.url_cache_for_test();
    REQUIRE(cache);
    cache->set_local_base("");  // disable local resolution

    auto resolved = cache->path_for("https://host.example.com/img/y.png");
    // Must NOT be the local_image path; should be under cache root.
    REQUIRE(resolved != local_image);
    REQUIRE(resolved.string().find("cache") != std::string::npos);
}

TEST_CASE("Save As preserves legacy shapes, aliases and unknown fields", "[config][tags]") {
    using nlohmann::json;
    TempDir tmp;
    const auto source = tmp.path() / "old.json";
    const auto copy = tmp.path() / "new.json";
    const auto original = json::parse(R"({
        "extra": {"revision": 7},
        "Cases": [null, {"meta": true, "Photos": [
            {}, "a.png", {"PATH":"b.png", "tag":"B", "vendor":42,
            "Tags":{"colors":["rose","blue"],"numbers":[1,9,0,10,1.5,"3"],
                    "labels":[" draft ","draft","",null],"extra":"keep"}},
            {"src":"c.png","tags":["legacy"]}, "untouched.png"
        ]}, {"files":["other.png"]}]
    })");
    write_text(source, original.dump());
    ComparisonConfigService svc;
    REQUIRE(svc.load(source.string()).ok);
    const auto& items = svc.config().groups.at(0).items;
    REQUIRE(items.size() == 4);
    CHECK(items[1].title == "B");
    CHECK(items[1].tags.colors.to_ulong() == 9);
    CHECK(items[1].tags.numbers.to_ulong() == 257);
    CHECK(items[1].tags.labels == std::set<std::string>{"draft"});

    for (const auto& item : items) write_text(tmp.path() / item.url, "data");
    REQUIRE(svc.switch_to(0).ok);
    idiff::ImageTags tags;
    tags.colors.set();
    tags.numbers.set(2);
    tags.add_label("Caffè #1");
    svc.set_tags(0, tags);
    svc.set_tags(1, {});
    svc.set_tags(2, tags);
    REQUIRE(svc.save(copy.string()).empty());
    CHECK(svc.config().source_path == copy.string());
    CHECK(json::parse(std::ifstream(source)) == original);
    const auto saved = json::parse(std::ifstream(copy));
    auto expected = original;
    auto& photos = expected["Cases"][1]["Photos"];
    photos[1] = {{"url","a.png"},{"tags",{
        {"colors", {"rose","ochre","teal","blue","violet"}},
        {"numbers",{3}}, {"labels",{"Caffè #1"}}}}};
    photos[2]["Tags"] = {{"extra","keep"}};
    photos[3]["idiffTags"] = photos[1]["tags"];
    CHECK(saved == expected);

    auto loaded = idiff::load_comparison_config(copy.string());
    REQUIRE(loaded.error.empty());
    CHECK(loaded.groups[0].items[2].tags.colors.all());
    CHECK(loaded.groups[0].items[0].tags.labels == tags.labels);
    svc.set_tags(0, {});
    REQUIRE(svc.save("").empty());
    CHECK(idiff::load_comparison_config(copy.string()).groups[0].items[0].tags.empty());
    CHECK_FALSE(svc.save(tmp.path().string()).empty());
    CHECK(svc.config().source_path == copy.string());
    CHECK(json::parse(std::ifstream(source)) == original);
}

TEST_CASE("Flat arrays, grouped arrays and URL maps round-trip tags", "[config][tags]") {
    TempDir tmp;
    const auto path = (tmp.path() / "config.json").string();
    for (const auto* input : {R"(["x.png"])", R"([[],["x.png"]])",
                              R"({"images":["x.png"]})", R"({"original":"file:///x.png"})"}) {
        write_text(path, input);
        auto cfg = idiff::load_comparison_config(path);
        REQUIRE(cfg.error.empty());
        REQUIRE(idiff::save_comparison_config(cfg, path).empty());
        CHECK(nlohmann::json::parse(std::ifstream(path)) == nlohmann::json::parse(input));
        auto& item = cfg.groups.at(0).items.at(0);
        item.tags.numbers.set(8);
        REQUIRE(idiff::save_comparison_config(cfg, path).empty());
        auto restored = idiff::load_comparison_config(path);
        REQUIRE(restored.error.empty());
        CHECK(restored.groups[0].items[0].tags.numbers[8]);
        CHECK(restored.groups[0].items[0].url == item.url);
    }
}
