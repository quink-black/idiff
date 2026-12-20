#ifndef IDIFF_APP_OVERLAY_H
#define IDIFF_APP_OVERLAY_H

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace idiff {

enum class OverlayOrientation { Vertical, Horizontal, Free };

struct OverlayState {
    float position = 0.5f;
    float angle = 0.0f;
    bool swapped = false;
    OverlayOrientation orientation = OverlayOrientation::Vertical;

    void orient(OverlayOrientation value) {
        orientation = value;
        if (value == OverlayOrientation::Vertical) angle = 0;
        if (value == OverlayOrientation::Horizontal) angle = 90;
    }
};

struct OverlayPolygon {
    struct Vertex { ImVec2 pos, uv; };
    Vertex vertices[5];
    int count = 0;
    bool full = false;
};

// Directed normal: a half turn intentionally reverses the visible sides.
struct OverlayDivider {
    ImVec2 center, normal;
    float extent, offset;
    bool swapped;

    OverlayDivider(ImVec2 origin, ImVec2 size, OverlayState state)
        : center(origin + size * 0.5f), swapped(state.swapped) {
        const float degrees = std::remainder(state.angle, 360.0f);
        const float radians = degrees * 0.01745329252f;
        normal = {std::abs(degrees) == 90 ? 0.0f : std::cos(radians),
                  std::abs(degrees) == 180 ? 0.0f : std::sin(radians)};
        extent = (std::abs(normal.x) * size.x + std::abs(normal.y) * size.y) * 0.5f;
        offset = (2 * state.position - 1) * extent;
    }

    float project(ImVec2 p) const {
        return (p.x - center.x) * normal.x + (p.y - center.y) * normal.y;
    }
    float distance(ImVec2 p) const { return project(p) - offset; }
    int slot(ImVec2 p) const { return (distance(p) >= 0) != swapped; }
    float position_at(ImVec2 p, float grab = 0) const {
        return extent > 0 ? std::clamp(0.5f + (project(p) - grab) / (2 * extent), 0.0f, 1.0f)
                          : 0.5f;
    }

    // Both endpoints are ordered along the tangent (-ny, nx). Clamping
    // each component also gives a usable point at a tangent corner.
    bool segment(ImVec2 lo, ImVec2 hi, ImVec2& a, ImVec2& b) const {
        if (hi.x <= lo.x || hi.y <= lo.y) return false;
        auto x = [&](float y, float fallback) {
            return normal.x == 0 ? fallback : std::clamp(center.x +
                (offset - (y - center.y) * normal.y) / normal.x, lo.x, hi.x);
        };
        auto y = [&](float x_pos, float fallback) {
            return normal.y == 0 ? fallback : std::clamp(center.y +
                (offset - (x_pos - center.x) * normal.x) / normal.y, lo.y, hi.y);
        };
        const float ax = normal.y > 0 ? hi.x : lo.x;
        const float bx = normal.y > 0 ? lo.x : hi.x;
        const float ay = normal.x > 0 ? lo.y : hi.y;
        const float by = normal.x > 0 ? hi.y : lo.y;
        a = {x(ay, ax), y(ax, ay)};
        b = {x(by, bx), y(bx, by)};
        const ImVec2 low(normal.x < 0 ? hi.x : lo.x, normal.y < 0 ? hi.y : lo.y);
        const ImVec2 high(normal.x < 0 ? lo.x : hi.x, normal.y < 0 ? lo.y : hi.y);
        return distance(low) <= 0 && distance(high) >= 0;
    }

    OverlayPolygon clip(ImVec2 lo, ImVec2 hi, int image) const {
        OverlayPolygon out;
        if (hi.x <= lo.x || hi.y <= lo.y) return out;
        using Vertex = OverlayPolygon::Vertex;
        const Vertex corners[] = {{lo, {0, 0}}, {{hi.x, lo.y}, {1, 0}},
                                  {hi, {1, 1}}, {{lo.x, hi.y}, {0, 1}}};
        float d[4];
        bool inside = false, outside = false;
        for (int i = 0; i < 4; ++i) {
            d[i] = distance(corners[i].pos) * (image == int(swapped) ? -1 : 1);
            inside |= d[i] > 0;
            outside |= d[i] < 0;
        }
        if (!inside) return out;
        out.full = !outside;
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) % 4;
            if (d[i] >= 0) out.vertices[out.count++] = corners[i];
            if ((d[i] < 0 && d[j] > 0) || (d[i] > 0 && d[j] < 0)) {
                // Always interpolate in increasing screen order so adjacent
                // tiles compute identical intersections on their shared edge.
                const int u = i < 2 ? i : j, v = i < 2 ? j : i;
                const float t = d[u] / (d[u] - d[v]);
                const auto& a = corners[u];
                const auto& b = corners[v];
                out.vertices[out.count++] = {a.pos + (b.pos - a.pos) * t,
                                             a.uv + (b.uv - a.uv) * t};
            }
        }
        return out;
    }
};

} // namespace idiff
#endif // IDIFF_APP_OVERLAY_H
