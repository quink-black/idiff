#include "app/io/texture_uploader.h"
#include "app/io/file_dialog.h"
#include "app/texture_types.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

using idiff::FileDialogFilter;
using idiff::FileDialogResult;
using idiff::IFileDialog;
using idiff::SdlTextureUploader;
using idiff::UploadRequest;

namespace {

class FakeFileDialog : public IFileDialog {
public:
    enum class Op { OpenMultiple, OpenSingle, Save };

    struct Call {
        Op op;
        std::vector<FileDialogFilter> filters;
        std::string default_name;
    };

    std::vector<Call> calls;
    FileDialogResult next;

    FileDialogResult open_multiple(
        const std::vector<FileDialogFilter>& filters) override {
        calls.push_back({Op::OpenMultiple, filters, {}});
        return next;
    }
    FileDialogResult open_single(
        const std::vector<FileDialogFilter>& filters) override {
        calls.push_back({Op::OpenSingle, filters, {}});
        return next;
    }
    FileDialogResult save(
        const std::vector<FileDialogFilter>& filters,
        std::string_view default_name) override {
        calls.push_back({Op::Save, filters, std::string(default_name)});
        return next;
    }
};

} // namespace

TEST_CASE("SdlTextureUploader rejects bad inputs without crashing", "[io]") {
    // We deliberately pass nullptr for the renderer.  A real upload
    // would dereference it; the validation guard must short-circuit
    // before ever calling SDL.
    SdlTextureUploader up(nullptr);

    UploadRequest empty;
    REQUIRE(up.upload(empty) == nullptr);

    std::vector<std::uint8_t> pixels(4 * 4 * 4, 0xff);
    UploadRequest req;
    req.pixels = pixels.data();
    req.width = 4;
    req.height = 4;
    req.channels = 3; // not RGBA -> rejected
    REQUIRE(up.upload(req) == nullptr);

    req.channels = 4;
    req.width = 0; // bad geometry -> rejected
    REQUIRE(up.upload(req) == nullptr);

    // Destroying nullptr is a no-op.
    up.destroy(nullptr);
}

TEST_CASE("Texture tiles project exactly into logical image space",
          "[io][large_image]") {
    const auto rect = idiff::project_tile_rect(
        18000, 9000, 4096, 2048, 2048, 2048,
        10.0f, 20.0f, 9000.0f, 4500.0f);

    REQUIRE(rect.x0 == 2058.0f);
    REQUIRE(rect.y0 == 1044.0f);
    REQUIRE(rect.x1 == 3082.0f);
    REQUIRE(rect.y1 == 2068.0f);
}

TEST_CASE("Media Save As copies original bytes only after consent", "[io][media]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "idiff_save_media_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto from = dir / fs::u8path(u8"source ' \u00e8.png");
    const auto to = dir / fs::u8path(u8"copy \u753b.png");
    const std::string bytes("a\0\xff\r\n", 5);
    std::ofstream(from, std::ios::binary) << bytes;
    auto read = [](const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    FakeFileDialog dialog;
    int prompts = 0;
    bool overwrite = false;
    auto confirm = [&](const std::string& path) {
        CHECK(path == to.u8string());
        ++prompts;
        return overwrite;
    };
    CHECK_FALSE(idiff::save_media_as(dialog, "https://example.org/a.png", confirm).empty());
    CHECK_FALSE(idiff::save_media_as(dialog, to.u8string(), confirm).empty());
    CHECK(dialog.calls.empty());
    auto save = [&]() { return idiff::save_media_as(dialog, from.u8string(), confirm); };
    CHECK(save().empty());
    REQUIRE(dialog.calls.size() == 1);
    CHECK(dialog.calls.front().default_name == from.filename().u8string());
    CHECK_FALSE(fs::exists(to));
    dialog.next.paths = {from.u8string()};
    CHECK_FALSE(save().empty());
    std::error_code ec;
    const auto alias = dir / "alias.png";
    fs::create_hard_link(from, alias, ec);
    if (!ec) {
        dialog.next.paths = {alias.u8string()};
        CHECK_FALSE(save().empty());
        CHECK(read(from) == bytes);
    }
    dialog.next.paths = {(dir / "missing" / "file").u8string()};
    CHECK_FALSE(save().empty());
    dialog.next.paths = {to.u8string()};
    CHECK(save().empty());
    CHECK(read(to) == bytes);
    CHECK(prompts == 0);
    std::ofstream(to) << "old";
    CHECK(save().empty());
    CHECK(read(to) == "old");
    CHECK(prompts == 1);
    overwrite = true;
    CHECK(save().empty());
    CHECK(prompts == 2);
    CHECK(read(to) == bytes);
    CHECK(read(from) == bytes);
    fs::remove_all(dir);
}

TEST_CASE("FakeFileDialog records what was asked of it", "[io]") {
    FakeFileDialog fake;

    fake.next = FileDialogResult{};
    fake.next.paths = {"/tmp/a.png", "/tmp/b.png"};

    std::vector<FileDialogFilter> filters = {
        {"PNG", "png"},
        {"JPEG", "jpg,jpeg"},
    };
    auto r = fake.open_multiple(filters);
    REQUIRE(r.paths.size() == 2);
    REQUIRE(r.error.empty());
    REQUIRE(fake.calls.size() == 1);
    REQUIRE(fake.calls[0].op == FakeFileDialog::Op::OpenMultiple);
    REQUIRE(fake.calls[0].filters.size() == 2);
    REQUIRE(fake.calls[0].filters[0].label == std::string_view("PNG"));

    fake.next = FileDialogResult{};
    fake.next.error = "permission denied";
    auto r2 = fake.open_single(filters);
    REQUIRE(r2.paths.empty());
    REQUIRE(r2.error == "permission denied");
    REQUIRE(fake.calls.back().op == FakeFileDialog::Op::OpenSingle);

    fake.next = FileDialogResult{}; // cancelled
    auto r3 = fake.save(filters, "viewport.png");
    REQUIRE(r3.paths.empty());
    REQUIRE(r3.error.empty());
    REQUIRE(fake.calls.back().op == FakeFileDialog::Op::Save);
    REQUIRE(fake.calls.back().default_name == "viewport.png");
}
