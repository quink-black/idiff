#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "app/screenshot_composer.h"
#include "core/image_impl.h"
#include "core/media_source.h"
#ifdef IDIFF_HAVE_RPC
#include "app/rpc_params.h"
#include "app/rpc/rpc_dispatcher.h"
#endif

using namespace idiff;
using Catch::Approx;

namespace {

float check_polygon(const OverlayPolygon& poly, const OverlayDivider& line,
                    int slot, ImVec2 size) {
    REQUIRE(poly.count <= 5);
    if (!poly.count) return 0;
    REQUIRE(poly.count >= 3);
    float area = 0;
    for (int i = 0; i < poly.count; ++i) {
        const auto& v = poly.vertices[i];
        const ImVec2 p = v.pos, q = poly.vertices[(i + 1) % poly.count].pos;
        REQUIRE(std::isfinite(p.x));
        REQUIRE(std::isfinite(p.y));
        CHECK(v.uv.x == Approx(p.x / size.x).margin(1e-5));
        CHECK(v.uv.y == Approx(p.y / size.y).margin(1e-5));
        CHECK(line.distance(p) * (slot ? 1 : -1) >= -0.001f);
        const auto r = poly.vertices[(i + 2) % poly.count].pos;
        CHECK((q.x-p.x)*(r.y-q.y) - (q.y-p.y)*(r.x-q.x) >= -0.01f);
        area += p.x * q.y - p.y * q.x;
    }
    return area * 0.5f;
}

struct OverlayFrame {
    Viewport vp;
    OverlayFrame() {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {800, 600};
        io.Fonts->Build();
        vp.set_mode(ComparisonMode::Overlay);
    }
    ~OverlayFrame() { ImGui::DestroyContext(); }

    void frame(ImVec2 mouse) {
        ImGui::GetIO().AddMousePosEvent(mouse.x, mouse.y);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 200});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("Test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        vp.update_overlay_drag({}, {400, 200}, mouse.x >= 0 && mouse.x < 400);
        auto* a = reinterpret_cast<SDL_Texture*>(1);
        auto* b = reinterpret_cast<SDL_Texture*>(2);
        const std::vector<TextureTile> tiles{{a, 0, 0, 100, 100}, {a, 100, 0, 100, 100}};
        vp.render({a, b}, {100, 200}, {50, 100}, {"A", "B"}, {}, {}, {}, {},
                  {{tiles, 200, 100}});
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
    }
};

} // namespace

TEST_CASE("Overlay projection and clipped tiles cover the viewport", "[overlay]") {
    for (ImVec2 size : {ImVec2(320, 180), ImVec2(180, 320), ImVec2(240, 240)}) {
        for (float angle : {0.f, 0.001f, 30.f, 45.f, 60.f, 89.999f, 90.f, 135.f, 180.f,
                            270.f, -27.37f, 359.999f, 720.f}) {
            for (float pos : {0.f, 0.17f, 0.5f, 0.8f, 1.f}) {
                CAPTURE(size.x, size.y, angle, pos);
                OverlayDivider line({}, size, {pos, angle});
                ImVec2 a, b;
                REQUIRE(line.segment({}, size, a, b));
                CHECK(std::abs(line.distance(a)) < 0.001f);
                CHECK(std::abs(line.distance(b)) < 0.001f);
                CHECK(line.position_at(a) == Approx(pos).margin(1e-5));
                if (pos == 0.5f) CHECK(line.distance(size * 0.5f) == 0);
                const auto left = line.clip({}, size, 0), right = line.clip({}, size, 1);
                const float area = check_polygon(left, line, 0, size) + check_polygon(right, line, 1, size);
                CHECK(area == Approx(size.x * size.y).epsilon(1e-5));
                if (pos == 0 || pos == 1) {
                    CHECK((pos == 0 ? left : right).count == 0);
                    CHECK((pos == 0 ? right : left).full);
                }
            }
        }
    }
    OverlayDivider empty({}, {}, {});
    ImVec2 a, b;
    CHECK_FALSE(empty.segment({}, {}, a, b));
    CHECK(empty.position_at({}) == 0.5f);
    CHECK(empty.clip({}, {0, 100}, 1).count == 0);
    OverlayDivider line({}, {100, 100}, {0.6f, 45});
    CHECK(line.clip({}, {100, 100}, 0).count == 5);
    const auto left = line.clip({}, {50, 100}, 0);
    const auto right = line.clip({50, 0}, {100, 100}, 0);
    CHECK(left.vertices[2].pos.y == right.vertices[right.count - 1].pos.y);
}

TEST_CASE("Overlay keeps directed sides through rotations, swaps and mode changes", "[overlay]") {
    Viewport vp;
    auto state = vp.overlay();
    auto line = [&] { return OverlayDivider({10, 20}, {100, 200}, state); };
    CHECK(line().distance({48, 30}) == -12);
    state.orient(OverlayOrientation::Horizontal);
    CHECK(line().distance({48, 132}) == 12);
    state.orient(OverlayOrientation::Free);
    CHECK(state.angle == 90);
    for (float angle : {179.9f, 180.1f, -180.1f, 540.f}) {
        state.angle = angle;
        CHECK(line().slot({20, 120}) == 1);
        state.swapped = true;
        CHECK(line().slot({20, 120}) == 0);
        state.swapped = false;
        CHECK(line().slot({20, 120}) == 1);
    }
    vp.set_overlay(state);
    vp.set_overlay_slider_pos(0.3f);
    for (auto mode : {ComparisonMode::Difference, ComparisonMode::Reveal, ComparisonMode::Split,
                      ComparisonMode::Overlay}) vp.set_mode(mode);
    CHECK(vp.overlay().angle == 540);
    CHECK(vp.overlay_slider_pos() == 0.3f);
}

TEST_CASE_METHOD(OverlayFrame, "Overlay maps hover and measurement to native pixels", "[overlay]") {
    vp.set_overlay({0.5f, 45, true, OverlayOrientation::Free});
    frame({300, 160});
    REQUIRE(vp.hover_valid());
    CHECK(vp.hover_cell_index() == 0);
    CHECK(vp.hover_pixel_x() == 75);
    CHECK(vp.hover_pixel_y() == 40);
    vp.begin_measurement({300, 160});
    vp.update_measurement({100, 80});
    const auto* m = vp.end_measurement();
    REQUIRE(m);
    CHECK(m->source_cell_index == 0);
    CHECK(m->x1 - m->x0 == 50);
    frame({100, 80});
    CHECK(vp.hover_cell_index() == 1);
    CHECK(vp.hover_pixel_x() == 50);
    CHECK(vp.visible_regions().size() == 2);
    vp.set_overlay_slider_pos(0);
    frame({100, 80});
    REQUIRE(vp.visible_regions().size() == 1);
    CHECK(vp.visible_regions()[0].slot == 0);
    // Texture requests use the enlarged display mat, not native hover pixels.
    CHECK(vp.visible_regions()[0].width == 200);
    CHECK(vp.visible_regions()[0].height == 100);
}

TEST_CASE_METHOD(OverlayFrame, "Overlay drag retains grab offset and rotation pivot", "[overlay]") {
    auto& io = ImGui::GetIO();
    frame({208, 30});
    io.AddMouseButtonEvent(0, true);
    frame({208, 30});
    REQUIRE(vp.overlay_slider_dragging());
    frame({108, 80});
    CHECK(vp.overlay_slider_pos() == Approx(0.25));
    frame({-50, 80});
    CHECK(vp.overlay_slider_pos() == 0);
    io.AddMouseButtonEvent(0, false);
    frame({100, 30});
    CHECK_FALSE(vp.overlay_slider_dragging());
    vp.set_overlay_slider_pos(0.25f);
    io.AddKeyEvent(ImGuiMod_Alt, true);
    io.AddMouseButtonEvent(0, true);
    frame({100, 30});
    frame({170, 100});
    CHECK(vp.overlay().orientation == OverlayOrientation::Free);
    CHECK(vp.overlay().angle == Approx(90));
    io.AddKeyEvent(ImGuiMod_Shift, true);
    frame({170, 100});
    frame({170, 131});
    CHECK(vp.overlay().angle == Approx(120));
    OverlayDivider line({}, {400, 200}, vp.overlay());
    CHECK(std::abs(line.distance({100, 100})) < 0.001f);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    frame({170, 131});
    frame({100, 170});
    frame({30, 101});
    frame({30, 99});
    CHECK(vp.overlay().angle > 270);
    CHECK(vp.overlay().angle < 272);
    const float before = vp.overlay().angle;
    frame({170, 101}); // crossing the pivot must not flip the sides
    CHECK(vp.overlay().angle == before);
    frame({100, 100});
    CHECK(std::isfinite(vp.overlay().angle));
    vp.set_mode(ComparisonMode::Split);
    CHECK_FALSE(vp.overlay_slider_dragging());
}

TEST_CASE_METHOD(OverlayFrame, "Overlay export projects the cropped source canvas", "[overlay]") {
    std::vector<ImageEntry> entries(2);
    for (int i = 0; i < 2; ++i) {
        entries[i].image = std::make_unique<Image>();
        entries[i].image->internal().mat = cv::Mat(50 * (i+1), 100 * (i+1), CV_8UC3,
                                                   cv::Scalar::all(i ? 200 : 10));
    }
    std::set<int> selection{0, 1};
    ComposeViewportInput in;
    in.entries = &entries;
    in.selection = &selection;
    in.mode = ComparisonMode::Overlay;
    in.viewport = &vp;
    auto shot = [&] { return compose_viewport(in, nullptr); };
    auto value = [](const cv::Mat& m, int x, int y) { return m.at<cv::Vec4b>(y, x)[0]; };
    frame({});
    auto image = shot();
    REQUIRE(image.size() == cv::Size(200, 100));
    CHECK(value(image, 99, 50) == 10);
    CHECK(value(image, 100, 50) == 255);
    CHECK(value(image, 101, 50) == 200);
    in.overlay.angle = 90;
    in.overlay.position = 0.25f;
    image = shot();
    CHECK(value(image, 140, 10) == 10);
    CHECK(value(image, 40, 30) == 200);
    in.overlay = {0.5f, 45, true, OverlayOrientation::Free};
    image = shot();
    CHECK(value(image, 90, 10) == 200);
    CHECK(value(image, 90, 90) == 10);
    // A non-square display pixel changes the exported slope. The screen
    // line x+y=300 maps to x+y/2=150, not the output's own diagonal.
    auto& mat = entries[1].image->internal().mat;
    mat = cv::Mat(200, 200, CV_8UC3, cv::Scalar::all(200));
    image = shot();
    CHECK(value(image, 150, 20) == 10);
    CHECK(value(image, 50, 180) == 200);
    mat = mat.rowRange(0, 100);
    vp.set_zoom(2);
    vp.set_pan(300, 100);
    image = shot();
    REQUIRE(image.size() == cv::Size(75, 50));
    CHECK(value(image, 20, 10) == 200);
    CHECK(value(image, 20, 45) == 10);
    in.overlay.position = 0.05f;
    image = shot();
    CHECK(cv::countNonZero(image.reshape(1, 1) == 200) == 0);
    CHECK(value(image, 0, 0) == 10);
    in.overlay.position = 1;
    CHECK(value(shot(), 0, 0) == 200);
    selection.erase(1);
    CHECK(value(shot(), 0, 0) == 10);
}

#ifdef IDIFF_HAVE_RPC
TEST_CASE("Overlay RPC options preserve legacy slider and validate overrides", "[overlay][rpc]") {
    using rpc_params::overlay_options;
    auto state = overlay_options({{"slider", 1.2}}, {});
    CHECK(state.position == 1);
    CHECK(state.angle == 0);
    auto shot = overlay_options({{"angle", -31}, {"swapped", true}}, state);
    CHECK(shot.orientation == OverlayOrientation::Free);
    CHECK(shot.swapped);
    CHECK_FALSE(state.swapped);
    CHECK(overlay_options({{"slider", 0.25}}, shot).angle == -31);
    CHECK(overlay_options({{"orientation", "horizontal"}}, shot).angle == 90);
    CHECK_THROWS_AS(overlay_options({{"swapped", 1}}, state), rpc::RpcException);
    CHECK_THROWS_AS(overlay_options({{"angle", "x"}}, state), rpc::RpcException);
    CHECK_THROWS_AS(overlay_options({{"orientation", "x"}}, state), rpc::RpcException);
}
#endif
