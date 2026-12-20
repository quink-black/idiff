// Smoke tests for AppController orchestration helpers.
//
// AppController now owns every domain service and exposes a handful of
// composite operations that used to live inline on App (and were
// therefore unreachable from any test that did not bring up SDL +
// ImGui).  These tests exercise the cross-service contracts that App
// previously relied on:
//
//   * remove_entry triggers library removal, selection remap,
//     label recomputation and a diff dirty mark in one shot.
//   * sort_entries_by_name and move_entry both keep the selection in
//     sync with the new positions.
//   * compute_display_labels shows each entry's parent directory (shortest
//     distinguishing path suffix) so origins stay visible, but preserves
//     custom labels such as comparison-config titles.
//   * timeline_length and get_ref_index forward
//     to the underlying service without modification.

#include <catch2/catch_test_macros.hpp>

#include "app/controller.h"
#include "app/io/texture_uploader.h"
#include "app/status_reporter.h"
#include "app/settings.h"
#include "app/ui/image_list.h"
#include "app/ui/tag_badges.h"
#include "app/app.h"
#include "domain/comparison_config_service.h"
#include "domain/diff_service.h"
#include "domain/image_library.h"
#include "domain/selection_model.h"
#include "core/image.h"        // IWYU pragma: keep
#include "core/image_loader.h"
#include "core/media_source.h" // IWYU pragma: keep
#include "core/url_cache.h"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {

// Minimal ITextureUploader: the controller helpers only need add/move/
// remove/sort to work, none of which call upload().  We still provide
// a real upload() in case future tests want to assert upload counts.
class CountingUploader : public idiff::ITextureUploader {
public:
    SDL_Texture* upload(const idiff::UploadRequest&) override {
        return reinterpret_cast<SDL_Texture*>(
            static_cast<std::uintptr_t>(++next_cookie_));
    }
    void destroy(SDL_Texture*) override { ++destroy_count_; }

    int destroy_count() const { return destroy_count_; }

private:
    std::uintptr_t next_cookie_ = 0;
    int destroy_count_ = 0;
};

// Records every call so tests can assert what reached the UI.
class RecordingStatusReporter : public idiff::IStatusReporter {
public:
    void set_status(const std::string& text) override {
        status_calls.push_back(text);
        current_status = text;
    }
    void append_status(const std::string& text) override {
        append_calls.push_back(text);
        if (text.empty()) return;
        if (!current_status.empty()) current_status += " | ";
        current_status += text;
    }
    void show_error(const std::string& title,
                    const std::string& message) override {
        error_titles.push_back(title);
        error_messages.push_back(message);
    }

    std::vector<std::string> status_calls;
    std::vector<std::string> append_calls;
    std::vector<std::string> error_titles;
    std::vector<std::string> error_messages;
    std::string current_status;
};

idiff::ImageEntry make_entry(const std::string& path,
                             const std::string& filename) {
    idiff::ImageEntry e;
    e.path = path;
    e.filename = filename;
    e.display_label = filename;
    return e;
}

// Drop a tiny solid-color PNG into a unique temp directory so
// ImageFileSource (created inside controller.load_images) can decode
// it.  Returns the absolute path; the caller owns cleanup.
std::string write_tmp_png(const std::string& tag,
                          const std::string& filename,
                          unsigned char fill = 128) {
    auto dir = std::filesystem::temp_directory_path()
             / ("idiff_ctrl_" + tag);
    std::filesystem::create_directories(dir);
    auto path = dir / filename;

    cv::Mat m(4, 4, CV_8UC3, cv::Scalar(fill, fill, fill));
    std::vector<std::uint8_t> buf;
    REQUIRE(cv::imencode(".png", m, buf));

    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.is_open());
    out.write(reinterpret_cast<const char*>(buf.data()),
              static_cast<std::streamsize>(buf.size()));
    out.close();
    return path.string();
}

// Stage a comparison config with one JSON group per `groups` entry and
// one source PNG per URL ("file:///<basename>" form); each item carries
// its own (filename, title) pair.  The caller then loads the config
// through ComparisonConfigService and calls stage_cache_files() so
// UrlCache::fetch() takes its disk fast path.
struct StagedConfig {
    std::filesystem::path dir;
    std::filesystem::path json;
    std::vector<std::string> urls;
    std::vector<std::string> source_pngs;
};

StagedConfig stage_comparison_config(
        const std::string& tag,
        const std::vector<
            std::vector<std::pair<std::string, std::string>>>& groups) {
    StagedConfig sc;
    sc.dir = std::filesystem::temp_directory_path()
           / ("idiff_ctrl_stage_" + tag);
    std::filesystem::remove_all(sc.dir);
    std::filesystem::create_directories(sc.dir);

    std::string json = "{\"groups\": [";
    for (std::size_t g = 0; g < groups.size(); ++g) {
        if (g) json += ",";
        json += "{\"name\": \"g" + std::to_string(g + 1) + "\", \"items\": [";
        for (std::size_t k = 0; k < groups[g].size(); ++k) {
            if (k) json += ",";
            const auto& [fname, title] = groups[g][k];
            const std::string url = "file:///" + fname;
            sc.urls.push_back(url);
            sc.source_pngs.push_back(write_tmp_png(
                tag, fname,
                static_cast<unsigned char>(100 + g * 10 + k)));
            json += "{\"url\": \"" + url + "\", \"title\": \"" + title +
                    "\"}";
        }
        json += "]}";
    }
    json += "]}";

    sc.json = sc.dir / (tag + ".json");
    std::ofstream out(sc.json, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << json;
    return sc;
}

// Copy each staged PNG onto the cache path the service computed for
// its URL so the fetch never touches the network.
void stage_cache_files(idiff::ComparisonConfigService& svc,
                       const StagedConfig& sc) {
    auto* cache = svc.url_cache_for_test();
    REQUIRE(cache != nullptr);
    for (std::size_t i = 0; i < sc.urls.size(); ++i) {
        auto target = cache->path_for(sc.urls[i]);
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::copy_file(sc.source_pngs[i], target,
            std::filesystem::copy_options::overwrite_existing);
    }
}

} // namespace

TEST_CASE("AppController::remove_entry coordinates library, selection, diff",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/x.png", "x.png"));
    controller.library().add(make_entry("/b/y.png", "y.png"));
    controller.library().add(make_entry("/c/z.png", "z.png"));

    controller.selection().insert(0);
    controller.selection().insert(2);

    controller.remove_entry(0);

    // x.png is gone; y.png and z.png remain at indices 0 and 1.
    REQUIRE(controller.library().all().size() == 2);
    REQUIRE(controller.library().all()[0].filename == "y.png");
    REQUIRE(controller.library().all()[1].filename == "z.png");

    // The previously-selected indices were {0, 2}; 0 dropped, 2 -> 1.
    REQUIRE(controller.selection().indices().size() == 1);
    REQUIRE(controller.selection().indices().count(1) == 1);

    // Diff cache is dirty so the next render recomputes it.
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::remove_entry ignores out-of-range indices",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/x.png", "x.png"));

    controller.remove_entry(-1);
    controller.remove_entry(99);

    REQUIRE(controller.library().all().size() == 1);
    // The library is unchanged so no texture destruction was triggered.
    REQUIRE(uploader.destroy_count() == 0);
}

TEST_CASE("AppController::sort_entries_by_name remaps the selection",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Reverse alphabetical order so the sort actually moves entries.
    controller.library().add(make_entry("/p/c.png", "c.png"));
    controller.library().add(make_entry("/p/b.png", "b.png"));
    controller.library().add(make_entry("/p/a.png", "a.png"));

    controller.selection().insert(0); // c.png
    controller.selection().insert(2); // a.png

    controller.sort_entries_by_name();

    REQUIRE(controller.library().all()[0].filename == "a.png");
    REQUIRE(controller.library().all()[1].filename == "b.png");
    REQUIRE(controller.library().all()[2].filename == "c.png");

    // c.png moved 0 -> 2, a.png moved 2 -> 0.  Selection follows.
    REQUIRE(controller.selection().indices() == std::set<int>{0, 2});
}

TEST_CASE("AppController::move_entry rejects no-op and bad indices",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/p/a.png", "a.png"));
    controller.library().add(make_entry("/p/b.png", "b.png"));
    controller.library().add(make_entry("/p/c.png", "c.png"));
    controller.selection().insert(0);

    controller.move_entry(1, 1);   // no-op
    controller.move_entry(-1, 0);  // reject
    controller.move_entry(0, 99);  // reject

    REQUIRE(controller.library().all()[0].filename == "a.png");
    REQUIRE(controller.library().all()[1].filename == "b.png");
    REQUIRE(controller.library().all()[2].filename == "c.png");
    REQUIRE(controller.selection().indices() == std::set<int>{0});

    controller.move_entry(0, 2);

    REQUIRE(controller.library().all()[0].filename == "b.png");
    REQUIRE(controller.library().all()[1].filename == "c.png");
    REQUIRE(controller.library().all()[2].filename == "a.png");
    REQUIRE(controller.selection().indices() == std::set<int>{2});
}

TEST_CASE("AppController::mark_as_reference sets reference without moving entry",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/p/a.png", "a.png"));
    controller.library().add(make_entry("/p/b.png", "b.png"));
    controller.library().add(make_entry("/p/c.png", "c.png"));
    controller.selection().insert(0);
    controller.selection().insert(1);

    controller.mark_as_reference(2);

    // Library order is unchanged -- entries stay where they are.
    REQUIRE(controller.library().all()[0].filename == "a.png");
    REQUIRE(controller.library().all()[1].filename == "b.png");
    REQUIRE(controller.library().all()[2].filename == "c.png");

    // The entry is added to the selection and designated as reference.
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1, 2});
    REQUIRE(controller.selection().has_explicit_reference());

    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 2);
    REQUIRE(controller.library().all()[ref].filename == "c.png");

    // Diff cache must be dirty so the next render recomputes against
    // the new reference.
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::mark_as_reference on an already-selected entry",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/p/a.png", "a.png"));
    controller.library().add(make_entry("/p/b.png", "b.png"));

    // a.png is at index 0, not yet selected.
    controller.mark_as_reference(0);

    // Library order is unchanged; a.png is now selected and the
    // explicit reference.
    REQUIRE(controller.library().all()[0].filename == "a.png");
    REQUIRE(controller.library().all()[1].filename == "b.png");
    REQUIRE(controller.selection().indices() == std::set<int>{0});
    REQUIRE(controller.selection().has_explicit_reference());

    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 0);
}

TEST_CASE("AppController::mark_as_reference ignores out-of-range indices",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/p/a.png", "a.png"));
    controller.selection().insert(0);

    controller.mark_as_reference(-1);
    controller.mark_as_reference(99);

    // Library and selection are unchanged.
    REQUIRE(controller.library().all().size() == 1);
    REQUIRE(controller.selection().indices() == std::set<int>{0});
}

TEST_CASE("AppController per-comparison reference persists across switches",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Two comparisons by filename stem: "a" and "b".  Two
    // directories so we can verify reference-path tracking is
    // directory-aware.
    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));
    controller.library().add(make_entry("/Foo/b.png", "b.png"));
    controller.library().add(make_entry("/Bar/b.png", "b.png"));

    // Activate comparison "a" (indices 0, 1) and pin /Bar/a.png as
    // reference.
    REQUIRE(controller.select_group(0));
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    controller.mark_as_reference(1);
    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 1);

    // Switch to comparison "b" (indices 2, 3); reference is the
    // implicit smallest selected index (no rule recorded for
    // comparison "b" yet).
    REQUIRE(controller.select_group(2));
    REQUIRE(controller.selection().indices() == std::set<int>{2, 3});
    controller.get_ref_index(ref);
    REQUIRE(ref == 2);
    REQUIRE_FALSE(controller.selection().has_explicit_reference());

    // Pin /Bar/b.png as comparison "b" reference and switch back
    // to "a".
    controller.mark_as_reference(3);
    REQUIRE(controller.select_group(0));
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    controller.get_ref_index(ref);
    // Comparison "a" should remember its pinned reference (/Bar/a.png).
    REQUIRE(ref == 1);
    REQUIRE(controller.selection().has_explicit_reference());

    // And comparison "b" should remember its pinned reference
    // (/Bar/b.png).
    REQUIRE(controller.select_group(2));
    controller.get_ref_index(ref);
    REQUIRE(ref == 3);
}

TEST_CASE("AppController::list_comparisons exposes file-stem comparisons",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));
    controller.library().add(make_entry("/Foo/b.png", "b.png"));

    auto comparisons = controller.list_comparisons();
    REQUIRE(comparisons.size() == 2);

    // Order is library-insertion-order of first occurrence.
    REQUIRE(comparisons[0].key == "file:a");
    REQUIRE(comparisons[0].entries == std::vector<int>{0, 1});
    REQUIRE(comparisons[0].current);

    REQUIRE(comparisons[1].key == "file:b");
    REQUIRE(comparisons[1].entries == std::vector<int>{2});
}

TEST_CASE("AppController::set_comparison_reference applies on next activation",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));
    controller.library().add(make_entry("/Foo/b.png", "b.png"));
    controller.library().add(make_entry("/Bar/b.png", "b.png"));

    // Record a reference for comparison "b" without ever activating it.
    REQUIRE(controller.set_comparison_reference("file:b", "/Bar/b.png"));

    // Activating comparison "b" should auto-mark /Bar/b.png as reference.
    REQUIRE(controller.select_group(2));
    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 3);
    REQUIRE(controller.selection().has_explicit_reference());
}

TEST_CASE("AppController::set_comparison_reference is robust to missing path",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));

    // Record a path that does not appear in any selected entry.
    REQUIRE(controller.set_comparison_reference("file:a", "/nowhere/a.png"));

    REQUIRE(controller.select_group(0));
    int ref = -1;
    controller.get_ref_index(ref);
    // Falls through to the implicit smallest-index rule.
    REQUIRE(ref == 0);
    REQUIRE_FALSE(controller.selection().has_explicit_reference());
}

TEST_CASE("AppController::set_comparison_reference rejects empty key",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    REQUIRE_FALSE(controller.set_comparison_reference("", "/x.png"));
    REQUIRE(controller.comparison_references().empty());
}

TEST_CASE("AppController::mark_as_reference narrows cross-comparison selection",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Two comparisons (stems "a" and "b") spread across two
    // directories.  Mimics the AI-driven workflow where an agent
    // calls library.set_reference once per file in a target
    // directory: each call lands in a different comparison.
    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));
    controller.library().add(make_entry("/Foo/b.png", "b.png"));
    controller.library().add(make_entry("/Bar/b.png", "b.png"));

    // Activate comparison "a" first (mimicking GUI / first-load
    // selection).
    REQUIRE(controller.select_group(0));
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});

    // Mark /Foo/a.png as reference for comparison "a".  Selection
    // stays in comparison "a" -- same comparison, just a reference
    // pin within the active set.
    controller.mark_as_reference(0);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 0);

    // Now mark /Foo/b.png (in comparison "b") as reference.  The
    // selection must narrow to comparison "b" rather than spilling
    // across both comparisons -- otherwise the viewport ends up
    // diffing /Foo/a.png against /Bar/b.png, which is meaningless.
    controller.mark_as_reference(2);
    REQUIRE(controller.selection().indices() == std::set<int>{2, 3});
    controller.get_ref_index(ref);
    REQUIRE(ref == 2);

    // Both per-comparison references were recorded so revisiting
    // either comparison restores its pin.
    REQUIRE(controller.comparison_references().at("file:a")
            == "/Foo/a.png");
    REQUIRE(controller.comparison_references().at("file:b")
            == "/Foo/b.png");

    // Switching back to comparison "a" via select_group restores
    // its pinned reference.
    REQUIRE(controller.select_group(0));
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    controller.get_ref_index(ref);
    REQUIRE(ref == 0);
}

TEST_CASE("AppController per-comparison reference survives entry removal",
          "[controller][comparison_reference]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/Foo/a.png", "a.png"));
    controller.library().add(make_entry("/Bar/a.png", "a.png"));

    REQUIRE(controller.select_group(0));
    controller.mark_as_reference(1);

    // Remove the pinned entry.  The recorded mapping points at a
    // path that is no longer present; the next activation should
    // fall through to the implicit reference without crashing.
    controller.remove_entry(1);
    controller.select_group(0);  // selection already covers comparison "a"
    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 0);
}

TEST_CASE("AppController::compute_display_labels disambiguates duplicates",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/run1/frame.png", "frame.png"));
    controller.library().add(make_entry("/run2/frame.png", "frame.png"));
    controller.library().add(make_entry("/run1/unique.png", "unique.png"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "run1/frame.png");
    REQUIRE(controller.library().all()[1].display_label == "run2/frame.png");
    REQUIRE(controller.library().all()[2].display_label == "run1/unique.png");
}

// Regression: entries that share a stem but differ only by extension
// (e.g. output/foo.jpeg vs input/foo.jpg) must still show their parent
// directory.  Filename-only disambiguation missed this because the
// filenames are technically distinct, yet the user cannot tell which
// directory each came from.
TEST_CASE("AppController::compute_display_labels shows parent dir for same-stem "
          "different-extension entries",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(
        make_entry("/Volumes/aigc/output/foo.jpeg", "foo.jpeg"));
    controller.library().add(
        make_entry("/Volumes/aigc/input/foo.jpg", "foo.jpg"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "output/foo.jpeg");
    REQUIRE(controller.library().all()[1].display_label == "input/foo.jpg");
}

// Regression: when the immediate parent directory is shared, the label
// must grow further up the tree to the shortest component that actually
// distinguishes the entries (foo/aaa vs bar/aaa), not just the nearest
// directory.  This is the case the original filename-only logic never
// handled -- two same-named files under the same subfolder in different
// roots.
TEST_CASE("AppController::compute_display_labels grows past a shared parent",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/foo/aaa/1.png", "1.png"));
    controller.library().add(make_entry("/bar/aaa/1.png", "1.png"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "foo/aaa/1.png");
    REQUIRE(controller.library().all()[1].display_label == "bar/aaa/1.png");
}

// Regression: the shortest distinguishing suffix is kept -- only as many
// directory components as needed for uniqueness, never the full path.
TEST_CASE("AppController::compute_display_labels keeps shortest distinguishing "
          "path suffix",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/b/c/1.png", "1.png"));
    controller.library().add(make_entry("/a/b/d/1.png", "1.png"));
    controller.library().add(make_entry("/x/y/z/2.png", "2.png"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "c/1.png");
    REQUIRE(controller.library().all()[1].display_label == "d/1.png");
    REQUIRE(controller.library().all()[2].display_label == "z/2.png");
}

// Regression: a mix of shared and distinct immediate parents -- the
// distinguishing depth differs per entry, so each gets the minimal suffix
// it needs (foo/aaa vs bar/aaa for the shared 1.png, but just z for 2.png).
TEST_CASE("AppController::compute_display_labels uses per-entry minimal depth",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/foo/aaa/1.png", "1.png"));
    controller.library().add(make_entry("/bar/aaa/1.png", "1.png"));
    controller.library().add(make_entry("/x/y/z/2.png", "2.png"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "foo/aaa/1.png");
    REQUIRE(controller.library().all()[1].display_label == "bar/aaa/1.png");
    REQUIRE(controller.library().all()[2].display_label == "z/2.png");
}

// Regression: the "(N frames)" suffix on multi-frame entries must survive
// compute_display_labels().  Previously the suffix was baked into
// display_label and got overwritten when the path-derived label was
// rebuilt.
TEST_CASE("AppController::compute_display_labels preserves frame-count suffix",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    auto e = make_entry("/run1/clip.yuv", "clip.yuv");
    e.label_suffix = " (300 frames)";
    controller.library().add(std::move(e));
    controller.library().add(make_entry("/run2/clip.yuv", "clip.yuv"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "run1/clip.yuv (300 frames)");
    REQUIRE(controller.library().all()[1].display_label == "run2/clip.yuv");
}

// Regression: entries flagged label_custom (SR result names, comparison-
// config titles) must keep their display_label verbatim even when
// compute_display_labels() runs after another image is loaded.
TEST_CASE("AppController::compute_display_labels preserves custom labels",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    auto sr = make_entry("/cache/out_sr_2x.png", "out_sr_2x.png");
    sr.display_label = "input.png (SR 2x)";
    sr.label_custom = true;
    controller.library().add(std::move(sr));
    controller.library().add(make_entry("/cache/input.png", "input.png"));

    controller.compute_display_labels();

    REQUIRE(controller.library().all()[0].display_label == "input.png (SR 2x)");
    REQUIRE(controller.library().all()[1].display_label == "cache/input.png");
}

TEST_CASE("AppController::compute_display_labels is a no-op on empty library",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.compute_display_labels(); // must not crash

    REQUIRE(controller.library().all().empty());
}

TEST_CASE("AppController forwards trivial queries to its services",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Empty selection -> reference is -1.
    int ref = 99;
    controller.get_ref_index(ref);
    REQUIRE(ref == -1);

    // No multi-frame entries -> timeline length clamps to 1.
    REQUIRE(controller.timeline_length() == 1);
}

TEST_CASE("AppController::sync_entries_to_timeline is silent on empty library",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.sync_entries_to_timeline();

    // No entries means sync_to() never reports anything; the reporter
    // must remain untouched and the diff must stay in its initial
    // (dirty) state without an extra mark_dirty edge.
    REQUIRE(reporter.status_calls.empty());
    REQUIRE(reporter.append_calls.empty());
}

TEST_CASE("AppController::reload_all_images is silent on empty library",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.reload_all_images();

    // No entries -> no work, no status update.  This matters because
    // the View menu fires reload_all_images() on every backend toggle
    // even when no images are loaded.
    REQUIRE(reporter.status_calls.empty());
}

TEST_CASE("AppController loader_backend round-trips through the setter",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Default matches ImageLoader::default_backend so load_images()
    // and reload_all_images() produce identical pixels until the user
    // explicitly switches.
    REQUIRE(controller.loader_backend() == idiff::ImageLoader::default_backend());

    // OpenCV is always compiled in, so it is the safe target for a
    // round-trip test that runs on every CI configuration.
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);
    REQUIRE(controller.loader_backend() == idiff::LoaderBackend::OpenCV);
}

TEST_CASE("AppController::load_images first load auto-selects up to two entries",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Use OpenCV explicitly so the test is deterministic regardless of
    // whether ImageMagick is compiled in on this build.
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p1 = write_tmp_png("first_load", "a.png");
    const auto p2 = write_tmp_png("first_load", "b.png");
    const auto p3 = write_tmp_png("first_load", "c.png");

    auto result = controller.load_images({p1, p2, p3});

    // Library now holds three entries, sorted by filename.
    REQUIRE(controller.library().all().size() == 3);
    REQUIRE(controller.library().all()[0].filename == "a.png");
    REQUIRE(controller.library().all()[1].filename == "b.png");
    REQUIRE(controller.library().all()[2].filename == "c.png");

    // First-load convenience: the first two entries are auto-selected
    // and the result tells the caller to switch the viewport mode.
    REQUIRE(result.did_first_load_select);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});

    // The diff cache was marked dirty so the next render recomputes it.
    REQUIRE(controller.diff().is_dirty());

    // Per-file status was reported through the reporter; the last one
    // wins so the current text mentions one of the loaded paths.
    REQUIRE_FALSE(reporter.current_status.empty());
    REQUIRE(reporter.current_status.find("Loaded:") != std::string::npos);
}

TEST_CASE("AppController::load_images appends without disturbing selection",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto a = write_tmp_png("append", "a.png");
    const auto b = write_tmp_png("append", "b.png");

    controller.load_images({a});

    // The caller pretends to manually pick a different selection set
    // (mimicking a user clicking around in the image list).
    controller.selection().clear();

    const auto c = write_tmp_png("append", "c.png");
    auto result = controller.load_images({b, c});

    // Library grew but the second call is not a "first load", so the
    // controller must NOT clobber the manual selection.
    REQUIRE(controller.library().all().size() == 3);
    REQUIRE_FALSE(result.did_first_load_select);
    REQUIRE(controller.selection().indices().empty());
}

TEST_CASE("AppController::load_images reports failures via the status reporter",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    auto result = controller.load_images({"/no/such/file.png"});

    // No entries were added, so the auto-select path did not fire.
    REQUIRE(controller.library().all().empty());
    REQUIRE_FALSE(result.did_first_load_select);

    // The failure was surfaced through the status reporter so the
    // user can see what went wrong.
    REQUIRE_FALSE(reporter.current_status.empty());
    REQUIRE(reporter.current_status.find("Failed to load:") != std::string::npos);

    // It must also raise a modal so a status-bar glance is not the
    // only chance the user has to notice the failure.
    REQUIRE(reporter.error_titles.size() == 1);
    REQUIRE(reporter.error_titles.front().find("Failed to load")
            != std::string::npos);
    REQUIRE(reporter.error_messages.size() == 1);
    REQUIRE(reporter.error_messages.front().find("/no/such/file.png")
            != std::string::npos);
}

TEST_CASE("AppController::load_comparison_config reports parse failure",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    auto dir = std::filesystem::temp_directory_path()
             / "idiff_ctrl_cfg_bad";
    std::filesystem::create_directories(dir);
    auto json_path = dir / "broken.json";
    {
        std::ofstream out(json_path, std::ios::binary | std::ios::trunc);
        out << "this is not valid json";
    }
    controller.comparison_config().set_cache_root_override(dir);

    auto result = controller.load_comparison_config(json_path.string());

    // Parse failure -> service stays empty, no implicit group switch.
    REQUIRE_FALSE(result.did_first_load_select);
    REQUIRE_FALSE(controller.comparison_config().has_config());
    REQUIRE(controller.library().all().empty());

    // The reason was surfaced through the status reporter.
    REQUIRE_FALSE(reporter.current_status.empty());
}

TEST_CASE("AppController::switch_to_comparison_group drives load_images and labels",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    // Stage a real PNG that the URL cache will resolve to.  Use a
    // unique scratch dir so back-to-back runs do not collide.
    auto dir = std::filesystem::temp_directory_path()
             / "idiff_ctrl_cfg_ok";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto image_path = write_tmp_png("cfg_ok", "real.png");

    // Write a minimal config that points at the staged PNG via a
    // file:// URL so UrlCache::fetch() takes its disk fast path.
    auto json_path = dir / "ok.json";
    {
        std::ofstream out(json_path, std::ios::binary | std::ios::trunc);
        out << R"({"groups": [{"name": "g1", "items": [
            {"url": "file:///cfgreal.png", "title": "My Label"}
        ]}]})";
    }

    // Drive load() through the service directly so we can stage the
    // URL on disk before the implicit switch_to(0) fires.  The
    // controller's load_comparison_config() helper would auto-switch
    // immediately and find nothing to fetch.
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(dir);
    REQUIRE(svc.load(json_path.string()).ok);

    // Stage real bytes at the cache path the service will look up.
    auto* cache = svc.url_cache_for_test();
    REQUIRE(cache != nullptr);
    {
        auto target = cache->path_for("file:///cfgreal.png");
        std::filesystem::create_directories(target.parent_path());
        // Copy the PNG payload so ImageFileSource can decode it.
        std::filesystem::copy_file(image_path, target,
            std::filesystem::copy_options::overwrite_existing);
    }

    auto result = controller.switch_to_comparison_group(0);

    // The fetched entry was loaded, auto-selected (two-entry default),
    // and relabelled with the human-friendly title from the config.
    // A direct group switch never reports first-load: the caller's
    // viewport mode must survive group navigation.
    REQUIRE(controller.library().all().size() == 1);
    REQUIRE(controller.library().all()[0].display_label == "My Label");
    REQUIRE(controller.library().all()[0].filename == "My Label");
    REQUIRE_FALSE(result.did_first_load_select);

    // Service status (e.g. "Loaded group ...") was forwarded last so
    // the status bar reflects the group switch, not the per-file load.
    REQUIRE_FALSE(reporter.current_status.empty());
}

TEST_CASE("AppController::switch_to_comparison_group ignores no-op switch",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // No config has been loaded; current_index stays -1.  Asking to
    // switch to -1 matches and the call must short-circuit without
    // touching the library, the diff, or the status reporter.
    auto result = controller.switch_to_comparison_group(-1);

    REQUIRE_FALSE(result.did_first_load_select);
    REQUIRE(controller.library().all().empty());
    REQUIRE(reporter.status_calls.empty());
}

TEST_CASE("AppController::switch_to_comparison_group carries the "
          "selection size over and never reports first-load",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    // Two groups of two images each so the selection carry-over has
    // room to differ from the two-entry default.
    auto sc = stage_comparison_config("carry",
        {{{"a1.png", "t11"}, {"a2.png", "t12"}},
         {{"b1.png", "t21"}, {"b2.png", "t22"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);

    auto r0 = controller.switch_to_comparison_group(0);
    // Empty previous selection -> two-entry default, but a manual
    // group switch must not claim first-load (the viewport mode the
    // user picked has to survive group navigation).
    REQUIRE_FALSE(r0.did_first_load_select);
    REQUIRE(controller.library().all().size() == 2);
    REQUIRE(controller.selection().indices().size() == 2);

    auto r1 = controller.switch_to_comparison_group(1);
    REQUIRE_FALSE(r1.did_first_load_select);
    // Previous selection held 2 -> the new group selects 2.
    REQUIRE(controller.library().all().size() == 2);
    REQUIRE(controller.selection().indices().size() == 2);

    // A 1-entry selection carries over as 1.
    controller.selection().clear();
    controller.selection().insert(0);
    REQUIRE_FALSE(controller.switch_to_comparison_group(0)
                      .did_first_load_select);
    REQUIRE(controller.selection().indices().size() == 1);

    // An empty selection falls back to the two-entry default.
    controller.selection().clear();
    REQUIRE_FALSE(controller.switch_to_comparison_group(1)
                      .did_first_load_select);
    REQUIRE(controller.selection().indices().size() == 2);
}

TEST_CASE("AppController::load_comparison_config reports first-load for "
          "the implicit initial switch",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    auto sc = stage_comparison_config("firstload",
        {{{"f1.png", "t11"}, {"f2.png", "t12"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    // Stage the cache files before any switch_to() runs: the service's
    // load() only parses -- fetching happens when the controller's
    // load_comparison_config() re-loads the config and immediately
    // switches to group 0.
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);

    // reload the config now that the cache files exist; the implicit
    // switch_to(0) this time finds both images.
    auto result = controller.load_comparison_config(sc.json.string());

    REQUIRE(result.did_first_load_select);
    REQUIRE(controller.library().all().size() == 2);
    REQUIRE(controller.selection().indices().size() == 2);
}

TEST_CASE("AppController::switch_to_comparison_group auto-selects the "
          "original-image config item as the reference",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    // g1, g3 and g4 carry an item titled 原图; g2 has none, so
    // switching there must fall back to the implicit (lowest-index)
    // reference.  Entries sort by cache basename before relabelling,
    // so the staged basenames pin each 原图 item to a known index:
    // index 0 in g1, index 2 in g4 (outside a two-entry carry-over).
    auto sc = stage_comparison_config("refauto",
        {{{"a1.png", "原图"}, {"a2.png", "ultra"}},
         {{"b1.png", "fidelity"}},
         {{"c1.png", "crop"}, {"c2.png", "原图"}},
         {{"d1.png", "x"}, {"d2.png", "y"}, {"d3.png", "原图"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);

    auto ref_label_of = [&controller]() {
        int ref = -1;
        controller.get_ref_index(ref);
        if (ref < 0 ||
            ref >= static_cast<int>(controller.library().all().size())) {
            return std::string();
        }
        return controller.library().all()[ref].display_label;
    };

    REQUIRE(controller.switch_to_comparison_group(0).did_first_load_select ==
            false);
    // The reference is the 原图 item, and it entered the selection so
    // overlay / diff actually use it.
    REQUIRE(ref_label_of() == "原图");
    REQUIRE(controller.selection().indices().size() == 2);
    bool ref_selected = false;
    for (int s : controller.selection().indices()) {
        if (controller.library().all()[s].display_label == "原图") {
            ref_selected = true;
        }
    }
    REQUIRE(ref_selected);

    // 原图 sorts outside the two-entry carry-over in g4 (d3.png, index
    // 2): it claims a carry-over slot instead of being appended, so
    // the selection stays at 2 and does not ratchet upward.
    REQUIRE(controller.switch_to_comparison_group(3).did_first_load_select ==
            false);
    REQUIRE(controller.selection().indices().size() == 2);
    REQUIRE(ref_label_of() == "原图");

    // No 原图 in this group -> implicit reference (lowest index).
    REQUIRE(controller.switch_to_comparison_group(1).did_first_load_select ==
            false);
    REQUIRE(ref_label_of() == "fidelity");

    // A group where 原图 is not the first entry still resolves to it
    // by title: g1.png/crop holds index 0, which the implicit rule
    // would pick, but the seeded reference wins.
    REQUIRE(controller.switch_to_comparison_group(2).did_first_load_select ==
            false);
    REQUIRE(controller.library().all()[0].display_label == "crop");
    REQUIRE(ref_label_of() == "原图");

    // Returning to g1 keeps the 原图 reference (per-comparison map).
    REQUIRE(controller.switch_to_comparison_group(0).did_first_load_select ==
            false);
    REQUIRE(ref_label_of() == "原图");

    // An explicit mark-as-reference outranks the seeded 原图 rule and
    // survives group navigation.
    int ultra_idx = -1;
    for (int i = 0;
         i < static_cast<int>(controller.library().all().size()); ++i) {
        if (controller.library().all()[i].display_label == "ultra") {
            ultra_idx = i;
        }
    }
    REQUIRE(ultra_idx >= 0);
    controller.mark_as_reference(ultra_idx);
    REQUIRE(ref_label_of() == "ultra");
    REQUIRE(controller.switch_to_comparison_group(1).did_first_load_select ==
            false);
    REQUIRE(controller.switch_to_comparison_group(0).did_first_load_select ==
            false);
    REQUIRE(ref_label_of() == "ultra");
}

TEST_CASE("AppController::group_indices maps ByName/ByFolder to the "
          "config group when a comparison config is active",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    auto sc = stage_comparison_config("grpmap",
        {{{"x1.png", "t11"}, {"x2.png", "t12"}, {"x3.png", "t13"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);
    REQUIRE(controller.switch_to_comparison_group(0).did_first_load_select ==
            false);
    REQUIRE(controller.library().all().size() == 3);

    // ByName (the default): config titles replaced the filenames, so
    // per-file stems would fragment the group; the active config
    // redefines grouping to the whole resident comparison group.
    REQUIRE(controller.group_indices(0) == std::set<int>{0, 1, 2});

    controller.set_group_mode(idiff::GroupMode::ByFolder);
    REQUIRE(controller.group_indices(2) == std::set<int>{0, 1, 2});

    controller.set_group_mode(idiff::GroupMode::None);
    REQUIRE(controller.group_indices(1) == std::set<int>{1});
}

TEST_CASE("AppController::reload_entry refreshes a single entry from disk",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p1 = write_tmp_png("reload_one", "a.png", 50);
    const auto p2 = write_tmp_png("reload_one", "b.png", 100);
    controller.load_images({p1, p2});

    // Clear dirty flags so we can detect reload side effects.
    for (auto& e : controller.library().all()) {
        e.texture_dirty = false;
    }

    controller.reload_entry(0);

    // Only the target entry is re-decoded and flagged dirty.
    REQUIRE(controller.library().all()[0].texture_dirty);
    REQUIRE_FALSE(controller.library().all()[1].texture_dirty);
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::reload_entry ignores out-of-range index",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p = write_tmp_png("reload_oob", "only.png");
    controller.load_images({p});

    const auto status_before = reporter.status_calls.size();

    controller.reload_entry(-1);
    controller.reload_entry(99);

    // No crash, no extra status messages beyond the load.
    REQUIRE(controller.library().all().size() == 1);
    REQUIRE(reporter.status_calls.size() == status_before);
}

TEST_CASE("AppController::reload_entries_by_path batch-reloads matched paths",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p1 = write_tmp_png("reload_batch", "x.png", 10);
    const auto p2 = write_tmp_png("reload_batch", "y.png", 20);
    const auto p3 = write_tmp_png("reload_batch", "z.png", 30);
    controller.load_images({p1, p2, p3});

    for (auto& e : controller.library().all()) {
        e.texture_dirty = false;
    }

    // Reload only two of the three.
    int reloaded = controller.reload_entries_by_path({p1, p3});

    REQUIRE(reloaded == 2);
    REQUIRE(controller.library().all()[0].texture_dirty);   // x.png
    REQUIRE_FALSE(controller.library().all()[1].texture_dirty); // y.png
    REQUIRE(controller.library().all()[2].texture_dirty);   // z.png
    REQUIRE(controller.diff().is_dirty());

    // Status message reports the reload count.
    REQUIRE_FALSE(reporter.status_calls.empty());
    REQUIRE(reporter.status_calls.back().find("2") != std::string::npos);
}

TEST_CASE("AppController::reload_entries_by_path skips unknown paths",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p = write_tmp_png("reload_skip", "real.png");
    controller.load_images({p});

    const auto status_before = reporter.status_calls.size();
    int reloaded = controller.reload_entries_by_path(
        {"/no/such/file.png", "/another/missing.png"});

    REQUIRE(reloaded == 0);
    // No extra status when nothing was reloaded.
    REQUIRE(reporter.status_calls.size() == status_before);
}

TEST_CASE("AppController::load_images deduplicates existing paths",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p1 = write_tmp_png("dedup", "img.png", 80);
    controller.load_images({p1});

    REQUIRE(controller.library().all().size() == 1);

    // Load the same path again -- should refresh, not duplicate.
    auto result = controller.load_images({p1});

    REQUIRE(controller.library().all().size() == 1);
    REQUIRE(controller.library().all()[0].texture_dirty);

    // The "Refreshed:" status message confirms dedup happened.
    bool found_refresh = false;
    for (const auto& s : reporter.status_calls) {
        if (s.find("Refreshed:") != std::string::npos) {
            found_refresh = true;
            break;
        }
    }
    REQUIRE(found_refresh);
}

TEST_CASE("AppController::load_images dedup mixed with new paths",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);

    const auto p1 = write_tmp_png("dedup_mix", "first.png", 10);
    controller.load_images({p1});
    REQUIRE(controller.library().all().size() == 1);

    // p1 already exists, p2 is new.
    const auto p2 = write_tmp_png("dedup_mix", "second.png", 20);
    controller.load_images({p1, p2});

    // Should have exactly 2 entries, not 3.
    REQUIRE(controller.library().all().size() == 2);
}

TEST_CASE("AppController::group_indices returns matching entries by stem",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // kid.jpg and kid.png share the stem "kid"; other.png is alone.
    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/other.png", "other.png"));

    auto group = controller.group_indices(0);
    REQUIRE(group == std::set<int>{0, 1});

    group = controller.group_indices(1);
    REQUIRE(group == std::set<int>{0, 1});

    group = controller.group_indices(2);
    REQUIRE(group == std::set<int>{2});
}

TEST_CASE("AppController::group_indices returns empty for out-of-range",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/x.png", "x.png"));

    REQUIRE(controller.group_indices(-1).empty());
    REQUIRE(controller.group_indices(99).empty());
}

TEST_CASE("AppController::select_group replaces selection with group",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/other.png", "other.png"));

    // Start with "other" selected, then switch to kid's group.
    controller.selection().insert(2);
    bool changed = controller.select_group(0);

    REQUIRE(changed);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::select_group no-op when already selected",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));

    controller.selection().insert(0);
    controller.selection().insert(1);

    bool changed = controller.select_group(0);
    REQUIRE_FALSE(changed);
}

TEST_CASE("AppController::click_in_group switches and selects all when "
          "selection is empty",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/other.png", "other.png"));

    auto action = controller.click_in_group(0);
    REQUIRE(action == idiff::AppController::GroupClickAction::Switched);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::click_in_group switches when clicking a foreign "
          "group",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/other.jpg", "other.jpg"));
    controller.library().add(make_entry("/d/other.png", "other.png"));

    // Active selection is the "kid" group; clicking inside the
    // "other" group must switch and select the whole new group.
    controller.selection().insert(0);
    controller.selection().insert(1);

    auto action = controller.click_in_group(2);
    REQUIRE(action == idiff::AppController::GroupClickAction::Switched);
    REQUIRE(controller.selection().indices() == std::set<int>{2, 3});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::click_in_group toggles a single entry within the "
          "active group",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Four images in the "kid" group plus one outsider.
    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/kid.bmp", "kid.bmp"));
    controller.library().add(make_entry("/d/kid.tif", "kid.tif"));
    controller.library().add(make_entry("/e/other.png", "other.png"));

    // Start with the entire "kid" group selected.
    controller.selection().insert(0);
    controller.selection().insert(1);
    controller.selection().insert(2);
    controller.selection().insert(3);

    // Clicking the third image must remove just that one, not the
    // whole group.
    auto action = controller.click_in_group(2);
    REQUIRE(action == idiff::AppController::GroupClickAction::Toggled);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1, 3});
    REQUIRE(controller.diff().is_dirty());

    // Clicking it again brings it back without affecting the others.
    action = controller.click_in_group(2);
    REQUIRE(action == idiff::AppController::GroupClickAction::Toggled);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1, 2, 3});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::click_in_group toggles within a partially "
          "selected active group",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.library().add(make_entry("/b/kid.png", "kid.png"));
    controller.library().add(make_entry("/c/kid.bmp", "kid.bmp"));

    // Only one image of the group is selected; another image in the
    // same group should still be treated as "inside" and toggle.
    controller.selection().insert(0);

    auto action = controller.click_in_group(2);
    REQUIRE(action == idiff::AppController::GroupClickAction::Toggled);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 2});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::click_in_group is a no-op for out-of-range",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a/kid.jpg", "kid.jpg"));
    controller.selection().insert(0);

    auto action = controller.click_in_group(99);
    REQUIRE(action == idiff::AppController::GroupClickAction::Noop);
    REQUIRE(controller.selection().indices() == std::set<int>{0});
}

TEST_CASE("AppController::click_in_group groups path-style filenames "
          "by basename stem",
          "[controller]") {
    // Reproduces the comparison-config flow where ImageEntry::filename
    // is overridden with a "subdir/name.ext" display label.  The two
    // variants of "role1" (one per subdir) must group together so the
    // user can switch between groups by clicking any image.
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(
        make_entry("/cache/a", "seedvr2_1x/role1.png"));
    controller.library().add(make_entry("/cache/b", "4k/role1.png"));
    controller.library().add(
        make_entry("/cache/c", "seedvr2_1x/role2.png"));
    controller.library().add(make_entry("/cache/d", "4k/role2.png"));

    // Both role1 variants should belong to the same group.
    REQUIRE(controller.group_indices(0) == std::set<int>{0, 1});
    REQUIRE(controller.group_indices(1) == std::set<int>{0, 1});
    REQUIRE(controller.group_indices(2) == std::set<int>{2, 3});

    // Active selection: one variant of role1.  Clicking any role2
    // entry must replace the selection with both role2 variants
    // (cross-group switch), not append to the existing selection.
    controller.selection().insert(0);
    auto action = controller.click_in_group(2);
    REQUIRE(action == idiff::AppController::GroupClickAction::Switched);
    REQUIRE(controller.selection().indices() == std::set<int>{2, 3});

    // Clicking the other role2 variant stays in the same group, so
    // we get a single-entry toggle instead of a fresh switch.
    action = controller.click_in_group(3);
    REQUIRE(action == idiff::AppController::GroupClickAction::Toggled);
    REQUIRE(controller.selection().indices() == std::set<int>{2});
}

TEST_CASE("AppController::select_range replaces selection",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a.png", "a.png"));
    controller.library().add(make_entry("/b.png", "b.png"));
    controller.library().add(make_entry("/c.png", "c.png"));
    controller.library().add(make_entry("/d.png", "d.png"));

    bool changed = controller.select_range(1, 3);
    REQUIRE(changed);
    REQUIRE(controller.selection().indices() == std::set<int>{1, 2, 3});
    REQUIRE(controller.diff().is_dirty());
}

TEST_CASE("AppController::select_range swaps reversed indices",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a.png", "a.png"));
    controller.library().add(make_entry("/b.png", "b.png"));
    controller.library().add(make_entry("/c.png", "c.png"));

    bool changed = controller.select_range(2, 0);
    REQUIRE(changed);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1, 2});
}

TEST_CASE("AppController::select_range clamps out-of-range indices",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    controller.library().add(make_entry("/a.png", "a.png"));
    controller.library().add(make_entry("/b.png", "b.png"));

    bool changed = controller.select_range(-5, 99);
    REQUIRE(changed);
    REQUIRE(controller.selection().indices() == std::set<int>{0, 1});
}

TEST_CASE("AppController::select_range no-op on empty library",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    bool changed = controller.select_range(0, 5);
    REQUIRE_FALSE(changed);
}

// Regression guard for the ByFolder grouping feature: a runtime mode
// change must re-sort the library so same-folder entries are contiguous.
// Before the fix, switching mode after load only stored the setting and
// never re-sorted, leaving entries in their previous (filename) order and
// fragmenting the folder groups.
TEST_CASE("AppController re-sorts by folder when mode changes at runtime",
          "[controller]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);

    // Interleave two folders in a non-folder order so a filename sort
    // does NOT cluster them.
    controller.library().add(make_entry("/dirA/2.png", "2.png"));
    controller.library().add(make_entry("/dirB/1.png", "1.png"));
    controller.library().add(make_entry("/dirA/1.png", "1.png"));
    controller.library().add(make_entry("/dirB/2.png", "2.png"));

    controller.set_group_mode(idiff::GroupMode::ByFolder);
    controller.sort_entries_by_name();

    // After sorting by folder, each folder must form one contiguous run:
    // once the folder key changes, it must never reappear.  This is the
    // invariant the visual grouping separators rely on.
    const auto& entries = controller.library().all();
    std::set<std::string> seen_folders;
    std::string current;
    bool in_run = false;
    for (const auto& e : entries) {
        std::string key = idiff::group_key_from_directory(e.path);
        if (!in_run || key != current) {
            // A new run starts: this folder must not have appeared before.
            REQUIRE(seen_folders.find(key) == seen_folders.end());
            seen_folders.insert(key);
            current = key;
            in_run = true;
        }
    }

    // group_indices for a dirA entry returns both dirA entries.
    int dirA_idx = -1;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (idiff::group_key_from_directory(entries[i].path) == "/dirA") {
            dirA_idx = static_cast<int>(i);
            break;
        }
    }
    REQUIRE(dirA_idx >= 0);
    auto group = controller.group_indices(dirA_idx);
    REQUIRE(group.size() == 2);
}

TEST_CASE("Pairwise clicks keep a fixed reference", "[controller][pairwise]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    for (const char* name : {"a.png", "b.png", "c.png", "d.png"}) {
        controller.library().add(make_entry(name, name));
    }
    auto& selection = controller.selection();
    auto check_pair = [&](int expected, int candidate) {
        int ref = -1;
        controller.get_ref_index(ref);
        REQUIRE(ref == expected);
        REQUIRE(selection.has_explicit_reference());
        REQUIRE(selection.indices() == std::set<int>{expected, candidate});
    };

    SECTION("focused arrows navigate visible rows across groups and follow mouse selection") {
        using namespace idiff;
        controller.set_pairwise_mode(true);
        controller.mark_as_reference(1);
        auto& entries = controller.library().all();
        ImageTags filter;
        filter.colors.set(0);
        for (int i : {0, 1, 3}) entries[i].tags = filter;
        entries[3].display_label = std::string(200, 'a');
        entries[3].tags.labels.insert(std::string(150, 'b'));
        entries[3].tags.numbers.set();
        bool compact = false;
        int anchor = -1;
        GroupMode mode = GroupMode::ByName;
        ImageListInputs in{};
        in.entries = &entries;
        in.selection = &selection;
        in.tag_filter = &filter;
        in.compact_tags = &compact;
        in.pairwise_mode = true;
        in.group_mode_ptr = &mode;
        in.last_clicked_index = &anchor;
        in.get_ref_index = [&](int& ref) { controller.get_ref_index(ref); };
        in.pairwise_target = [&](int dir) { return controller.pairwise_target(dir, filter); };
        in.on_click_entry = [&](int index) { controller.click_in_group(index); };

        ImGui::CreateContext();
        struct Cleanup { ~Cleanup() { ImGui::DestroyContext(); } } cleanup;
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {800, 600};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.Fonts->Build();
        auto frame = [&](bool typing = false) {
            ImGui::NewFrame();
            io.WantTextInput = typing;
            render_image_list(in);
            ImGui::Render();
        };
        auto press = [&](ImGuiKey key, bool typing = false) {
            io.AddKeyEvent(key, true);
            frame(typing);
            io.AddKeyEvent(key, false);
            frame();
        };
        frame();
        frame();
        press(ImGuiKey_DownArrow);
        check_pair(1, 3);
        CHECK(anchor == 3);
        press(ImGuiKey_DownArrow);
        check_pair(1, 3);
        press(ImGuiKey_UpArrow, true);
        check_pair(1, 3);
        frame();
        press(ImGuiKey_UpArrow);
        check_pair(1, 1);
        compact = true;
        ImGui::StyleColorsLight();
        press(ImGuiKey_UpArrow);
        check_pair(1, 0);
        press(ImGuiKey_UpArrow);
        check_pair(1, 0);
        in.on_click_entry(3);
        press(ImGuiKey_UpArrow);
        check_pair(1, 1);

        ImGui::NewFrame();
        ImGui::SetNextWindowFocus();
        ImGui::Begin("Other panel");
        ImGui::End();
        render_image_list(in);
        ImGui::Render();
        press(ImGuiKey_DownArrow);
        check_pair(1, 1);
    }

    SECTION("number shortcuts respect the filter and protect the paired reference") {
        controller.set_group_mode(idiff::GroupMode::None);
        controller.click_in_group(0);
        controller.click_in_group(1);
        auto& ref = controller.library().at(0).tags;
        auto& candidate = controller.library().at(1).tags;
        ref.colors.set(0);
        const auto filter = ref;
        controller.toggle_number_tag(1, filter);
        CHECK(ref.numbers[0]);
        CHECK(candidate.empty());
        controller.mark_as_reference(0);
        controller.set_pairwise_mode(true);
        controller.toggle_number_tag(9, {});
        CHECK_FALSE(ref.numbers[8]);
        CHECK(candidate.numbers[8]);
        controller.toggle_number_tag(9, {});
        CHECK(candidate.empty());
        check_pair(0, 1);
    }

    SECTION("flat mode keeps multi-selection until enabled and resumes on disable") {
        controller.set_group_mode(idiff::GroupMode::None);
        REQUIRE_FALSE(controller.pairwise_mode());
        for (int i = 0; i < 4; ++i) controller.click_in_group(i);
        REQUIRE(selection.size() == 4);
        controller.mark_as_reference(2);
        controller.set_pairwise_mode(true);
        check_pair(2, 0);
        controller.click_in_group(1);
        check_pair(2, 1);
        controller.set_pairwise_mode(false);
        check_pair(2, 1);
        controller.click_in_group(3);
        REQUIRE(selection.indices() == std::set<int>{1, 2, 3});
    }

    SECTION("loading another image preserves the pair through sorting") {
        controller.set_group_mode(idiff::GroupMode::None);
        controller.set_pairwise_mode(true);
        controller.click_in_group(3);
        controller.click_in_group(1);
        controller.load_images({write_tmp_png("pairwise_append", "0.png")});
        check_pair(4, 2);
        REQUIRE(controller.library().all()[4].filename == "d.png");
    }

    SECTION("automatic reference is pinned before a lower index is clicked") {
        selection.replace({1, 2, 3});
        REQUIRE_FALSE(selection.has_explicit_reference());
        controller.set_pairwise_mode(true);
        check_pair(1, 2);
        controller.click_in_group(0);
        check_pair(1, 0);
    }

    SECTION("labels, checkboxes and range endpoints use one candidate") {
        controller.set_pairwise_mode(true);
        REQUIRE(selection.empty());
        controller.click_in_group(0);
        check_pair(0, 0);
        for (int i : {1, 2, 2, 3, 0}) {
            controller.click_in_group(i);
            check_pair(0, i);
        }
        REQUIRE(controller.select_range(0, 3));
        check_pair(0, 3);
        REQUIRE_FALSE(controller.select_range(1, 3));
        selection.replace({0, 1, 2, 3});
        controller.on_selection_changed();
        check_pair(0, 1);
    }

    SECTION("marking swaps roles or replaces the reference only") {
        controller.set_pairwise_mode(true);
        controller.click_in_group(3);
        controller.click_in_group(1);
        controller.mark_as_reference(1);
        check_pair(1, 3);
        controller.mark_as_reference(2);
        check_pair(2, 3);
        controller.click_in_group(2);
        controller.mark_as_reference(0);
        check_pair(0, 0);
    }

    SECTION("removal remaps the reference or pins the surviving candidate") {
        controller.set_pairwise_mode(true);
        controller.click_in_group(2);
        controller.click_in_group(0);
        controller.remove_entry(0);
        check_pair(1, 1);
        controller.click_in_group(2);
        controller.remove_entry(1);
        check_pair(1, 1);
        REQUIRE(controller.library().all()[1].filename == "d.png");
        controller.remove_entry(1);
        REQUIRE(selection.empty());
        controller.click_in_group(0);
        check_pair(0, 0);
    }
}

TEST_CASE("Pairwise group selection restores references before trimming",
          "[controller][pairwise]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    for (const char* dir : {"/one/", "/two/"}) {
        for (const char* name : {"a.png", "b.png", "c.png"}) {
            controller.library().add(make_entry(std::string(dir) + name, name));
        }
    }
    controller.set_group_mode(idiff::GroupMode::ByFolder);
    controller.set_pairwise_mode(true);
    controller.select_group(0);
    controller.mark_as_reference(2);
    controller.select_group(3);
    controller.mark_as_reference(5);
    for (int index : {0, 3}) {
        REQUIRE(controller.select_group(index));
        int ref = -1;
        controller.get_ref_index(ref);
        REQUIRE(ref == index + 2);
        REQUIRE(controller.selection().indices() == std::set<int>{index, ref});
    }
}

TEST_CASE("Pairwise comparison configs remember each group's reference",
          "[controller][pairwise]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);
    controller.set_pairwise_mode(true);
    auto sc = stage_comparison_config("pairwise",
        {{{"a1.png", "one"}, {"a2.png", "two"}, {"a3.png", "原图"}},
         {{"b1.png", "three"}, {"b2.png", "four"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);

    controller.switch_to_comparison_group(0);
    int ref = -1;
    controller.get_ref_index(ref);
    REQUIRE(ref == 2);
    controller.click_in_group(1);
    REQUIRE(controller.selection().indices() == std::set<int>{1, 2});
    controller.mark_as_reference(1);
    controller.switch_to_comparison_group(1);
    controller.get_ref_index(ref);
    REQUIRE(ref == 0);
    REQUIRE(controller.selection().has_explicit_reference());
    controller.switch_to_comparison_group(0);
    controller.get_ref_index(ref);
    REQUIRE(ref == 1);
    REQUIRE(controller.selection().size() == 2);
}

TEST_CASE("Pairwise preference round-trips through settings", "[settings][pairwise]") {
    auto path = std::filesystem::temp_directory_path() / "idiff_pairwise_settings.txt";
    idiff::AppSettings settings;
    REQUIRE_FALSE(settings.pairwise_mode);
    std::ofstream(path) << "panel.pairwise_mode=true\n";
    CHECK_FALSE(idiff::AppSettings::load(path.string()).compact_tags);
    settings.compact_tags = true;
    settings.pairwise_mode = true;
    REQUIRE(settings.save(path.string()));
    REQUIRE(idiff::AppSettings::load(path.string()).pairwise_mode);
    CHECK(idiff::AppSettings::load(path.string()).compact_tags);
    std::filesystem::remove(path);
}

TEST_CASE("Inspector histograms follow decoded still pixels and reloads",
          "[controller][inspector]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    controller.set_loader_backend(idiff::LoaderBackend::OpenCV);
    const auto path = write_tmp_png("inspector_hist", "test.png", 45);
    controller.load_images({path});
    auto& entry = controller.library().all().at(0);
    REQUIRE(entry.is_still_image());
    REQUIRE_FALSE(entry.still_histogram());
    REQUIRE(entry.ensure_decoded());
    const auto* hist = entry.still_histogram();
    REQUIRE(hist);
    REQUIRE(hist->r[45] == 16);
    REQUIRE(entry.still_histogram() == hist);

    write_tmp_png("inspector_hist", "test.png", 200);
    controller.reload_entry(0);
    REQUIRE_FALSE(entry.histogram);
    REQUIRE(entry.ensure_decoded());
    REQUIRE(entry.still_histogram());
    REQUIRE(entry.still_histogram()->r[45] == 0);
    REQUIRE(entry.still_histogram()->r[200] == 16);
}

TEST_CASE("Inspector remembers both stacked views", "[settings][inspector]") {
    const auto path = std::filesystem::temp_directory_path() / "idiff_inspector_test.txt";
    idiff::AppSettings settings;
    for (int panel : {5, 6}) {
        settings.inspector_panel = panel;
        REQUIRE(settings.save(path.string()));
        REQUIRE(idiff::AppSettings::load(path.string()).inspector_panel == panel);
    }
    std::filesystem::remove(path);
}

TEST_CASE("Badge colors are stable across entries and builds", "[tags]") {
    using namespace idiff;
    for (int i = 1; i <= 9; ++i) {
        const auto color = number_badge_color(i);
        CHECK(color == badge_palette[i - 1]);
        CHECK(color == number_badge_color(i));
    }
    CHECK(number_badge_color(1) == IM_COL32(226, 163, 172, 255));
    CHECK(text_badge_color("draft") == IM_COL32(187, 203, 143, 255));
    CHECK(text_badge_color(std::string("draft")) == text_badge_color("draft"));
    CHECK(text_badge_color("Draft") == badge_palette[1]);
    CHECK(text_badge_color(u8"Caff\u00e8") == badge_palette[6]);
}

TEST_CASE("Clearing a category preserves all unrelated tags", "[tags]") {
    using namespace idiff;
    for (auto category : {TagCategory::Numeric, TagCategory::Colors, TagCategory::Texts, TagCategory::All}) {
        ImageTags tags;
        tags.colors.set();
        tags.numbers.set();
        tags.labels = {"Test", "test"};
        CHECK(tags.clear(category));
        CHECK_FALSE(tags.clear(category));
        const bool all = category == TagCategory::All;
        CHECK(tags.colors.count() == ((all || category == TagCategory::Colors) ? 0 : 5));
        CHECK(tags.numbers.count() == ((all || category == TagCategory::Numeric) ? 0 : 9));
        CHECK(tags.labels.size() == ((all || category == TagCategory::Texts) ? 0 : 2));
    }
}

TEST_CASE("Comparison tags follow item identity across groups, sorting and saves",
          "[controller][config][tags]") {
    CountingUploader uploader;
    RecordingStatusReporter reporter;
    idiff::AppController controller(uploader, reporter);
    auto sc = stage_comparison_config("config_tags",
        {{{"repeat.png","A"},{"repeat.png","B"},{"a.png","Z"}},
         {{"repeat.png","C"}}});
    auto& svc = controller.comparison_config();
    svc.set_cache_root_override(sc.dir);
    REQUIRE(svc.load(sc.json.string()).ok);
    stage_cache_files(svc, sc);
    controller.switch_to_comparison_group(0);
    auto& entries = controller.library().all();
    REQUIRE(entries.size() == 3);
    REQUIRE(entries[0].display_label == "Z");
    // The staged file:// URLs have real cache files but are not original local paths.
    CHECK_FALSE(entries[0].has_local_source());
    for (auto& entry : entries) entry.tags.add_label(entry.display_label);
    controller.move_entry(0, 2);
    controller.switch_to_comparison_group(1);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].tags.empty());
    entries[0].tags.numbers.set(8);
    controller.switch_to_comparison_group(0);
    REQUIRE(entries.size() == 3);
    for (const auto& entry : entries)
        CHECK(entry.tags.labels.count(entry.display_label) == 1);
    SECTION("global clear includes hidden entries and inactive groups without saving") {
        controller.set_pairwise_mode(true);
        controller.mark_as_reference(0);
        controller.click_in_group(1);
        const auto selected = controller.selection().indices();
        idiff::ImageTags filter;
        filter.labels.insert("A");
        for (auto& entry : entries) entry.tags.numbers.set();
        REQUIRE_FALSE(entries[0].tags.matches(filter));
        REQUIRE(controller.save_comparison_config());
        controller.clear_tags(idiff::TagCategory::Numeric);
        CHECK(controller.selection().indices() == selected);
        int ref = -1;
        controller.get_ref_index(ref);
        CHECK(ref == 0);
        for (const auto& entry : entries) {
            CHECK(entry.tags.numbers.none());
            CHECK(entry.tags.labels.count(entry.display_label) == 1);
        }
        controller.switch_to_comparison_group(1);
        REQUIRE(entries.size() == 1);
        CHECK(entries.front().tags.empty());
        CHECK(idiff::load_comparison_config(sc.json.string()).groups[1].items[0].tags.numbers[8]);
        REQUIRE(controller.save_comparison_config());
        const auto saved = idiff::load_comparison_config(sc.json.string());
        CHECK(saved.groups[1].items[0].tags.empty());
        CHECK(saved.groups[0].items[0].tags.labels.count("A") == 1);
        CHECK(saved.groups[0].items[0].tags.numbers.none());
    }
    SECTION("save as retains edits") {
        entries[0].tags.colors.set(3);
        const auto copy = (sc.dir / "saved.json").string();
        REQUIRE(controller.save_comparison_config(copy));
        entries[0].tags.colors.set(4);
        REQUIRE(controller.save_comparison_config());
        CHECK(idiff::load_comparison_config(sc.json.string()).groups[0].items[2].tags.empty());
        controller.load_comparison_config(copy);
        REQUIRE(entries.size() == 3);
        CHECK(entries[0].tags.colors.count() == 2);
        for (const auto& entry : entries)
            CHECK(entry.tags.labels.count(entry.display_label) == 1);
        controller.switch_to_comparison_group(1);
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].tags.numbers[8]);
    }
    std::filesystem::remove_all(sc.dir);
}
