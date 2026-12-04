#ifndef IDIFF_DOMAIN_TEXTURE_TILE_CACHE_H
#define IDIFF_DOMAIN_TEXTURE_TILE_CACHE_H

#include "app/texture_types.h"

#include <functional>
#include <vector>

namespace idiff {

class ITextureUploader;

struct TextureTileSource {
    std::vector<TextureTile>* tiles;
    int width = 0;
    int height = 0;
    VisibleImageRegion visible;
};

void update_texture_tiles(
    const std::vector<TextureTileSource>& sources, int tile_width,
    int tile_height, std::size_t budget, ITextureUploader& uploader,
    const std::function<SDL_Texture*(std::size_t, const TextureTile&)>& upload,
    std::size_t max_uploads);

} // namespace idiff

#endif // IDIFF_DOMAIN_TEXTURE_TILE_CACHE_H
