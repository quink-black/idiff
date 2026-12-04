#include "domain/texture_tile_cache.h"

#include "app/io/texture_uploader.h"

#include <algorithm>

namespace idiff {
namespace {

bool same_tile(const TextureTile& a, const TextureTile& b) {
    return a.x == b.x && a.y == b.y &&
           a.width == b.width && a.height == b.height;
}

struct TileRequest {
    std::size_t source;
    TextureTile tile;
    bool admitted = false;
};

std::size_t tile_bytes(const TextureTile& tile) {
    return static_cast<std::size_t>(tile.width) * tile.height * 4u;
}

} // namespace

void update_texture_tiles(
    const std::vector<TextureTileSource>& sources, int tile_width,
    int tile_height, std::size_t budget, ITextureUploader& uploader,
    const std::function<SDL_Texture*(std::size_t, const TextureTile&)>& upload,
    std::size_t max_uploads) {
    std::vector<TileRequest> visible;
    std::vector<TileRequest> prefetch;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const auto& source = sources[i];
        const auto& region = source.visible;
        const int width = std::min(region.width, source.width - region.x);
        const int height = std::min(region.height, source.height - region.y);
        if (width <= 0 || height <= 0) continue;

        const int first_x = region.x / tile_width;
        const int first_y = region.y / tile_height;
        const int last_x = (region.x + width - 1) / tile_width;
        const int last_y = (region.y + height - 1) / tile_height;
        const int end_x = std::min(last_x + 1, (source.width - 1) / tile_width);
        const int end_y = std::min(last_y + 1, (source.height - 1) / tile_height);
        for (int ty = std::max(0, first_y - 1); ty <= end_y; ++ty) {
            for (int tx = std::max(0, first_x - 1); tx <= end_x; ++tx) {
                const int x = tx * tile_width;
                const int y = ty * tile_height;
                TextureTile tile{nullptr, x, y, std::min(tile_width, source.width - x),
                                 std::min(tile_height, source.height - y)};
                auto& requests = tx >= first_x && tx <= last_x &&
                                 ty >= first_y && ty <= last_y ? visible : prefetch;
                requests.push_back({i, tile});
            }
        }
    }
    if (visible.empty()) return;

    /* Admit tiles in a fixed order so an over-budget viewport keeps the
     * same fallback regions across frames, regardless of cache contents.
     */
    std::vector<std::vector<TextureTile*>> admitted(sources.size());
    auto admit = [&](TileRequest& request) {
        const auto bytes = tile_bytes(request.tile);
        if (bytes > budget) return false;
        budget -= bytes;
        request.admitted = true;
        admitted[request.source].push_back(&request.tile);
        return true;
    };
    bool all_visible_fit = true;
    for (auto& request : visible) {
        if (!admit(request)) all_visible_fit = false;
    }
    if (all_visible_fit) {
        for (auto& request : prefetch) admit(request);
    }

    for (std::size_t i = 0; i < sources.size(); ++i) {
        auto& resident = *sources[i].tiles;
        const auto& planned = admitted[i];
        const auto end = std::remove_if(resident.begin(), resident.end(), [&](const TextureTile& tile) {
            auto match = std::find_if(planned.begin(), planned.end(),
                [&](const TextureTile* candidate) { return same_tile(tile, *candidate); });
            if (match != planned.end()) {
                (*match)->texture = tile.texture;
                return false;
            }
            const auto bytes = tile_bytes(tile);
            if (bytes <= budget) {
                budget -= bytes;
                return false;
            }
            uploader.destroy(tile.texture);
            return true;
        });
        resident.erase(end, resident.end());
    }

    /* Finish visible uploads across all sources before using an upload
     * allowance on prefetch.
     */
    std::vector<std::size_t> uploads(sources.size(), 0);
    auto upload_missing = [&](TileRequest& request) {
        const std::size_t i = request.source;
        auto& tile = request.tile;
        if (!request.admitted || tile.texture) return true;
        if (!max_uploads || uploads[i] >= 4) return false;
        tile.texture = upload(i, tile);
        if (!tile.texture) return false;
        sources[i].tiles->push_back(tile);
        ++uploads[i];
        --max_uploads;
        return true;
    };
    bool visible_ready = true;
    for (auto& request : visible) {
        if (!upload_missing(request)) visible_ready = false;
    }
    if (all_visible_fit && visible_ready) {
        for (auto& request : prefetch) upload_missing(request);
    }
}

} // namespace idiff
