#pragma once
// Mip alpha scaled to keep the coverage of the top level (alpha-tested textures: leaves and grass
// stay as dense in the distance as up close).
#include <cstddef>

namespace DirectX { struct Image; }

namespace lodlite::render {

// DirectXTex's ScaleMipMapsAlphaForCoverage on R8G8B8A8_UNORM levels, in place: the same arithmetic
// (DirectXMath calls in the same order, so the same bytes), with the rows split over threads and
// uniform 2x2 blocks (most of an atlas page) looked up. The library's single-threaded pass took
// about 10 s per 4096 page. levels[0] is the reference and is left as it is; throws for another format.
// Same bytes only while neither build uses /arch:AVX or higher (XMVectorSum then adds in another order).
void scaleAlphaForCoverage(const DirectX::Image* levels, size_t count, float alphaRef);

}
