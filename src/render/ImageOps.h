#pragma once
// CPU image helpers shared by bakers and atlas packing.
#include "Image.h"

#include <array>
#include <cstdint>
#include <vector>

namespace lodlite::render {

// Spreads the RGB of covered pixels (alpha > 0) into uncovered ones, 'passes' pixels
// deep, then fills the rest with the mean covered colour. Alpha is left as is: keeps
// mipmaps and filtering from pulling black (or garbage) into cut-out edges. Every
// image in 'images' shares the coverage of the first.
void dilate(const std::vector<Image*>& images, int passes);

// Images side by side, top-aligned (previews, simple strips).
Image hstack(const std::vector<const Image*>& images);

// Half size, 2x2 box (at least 1x1).
Image halve(const Image& src);

// What lies past an image's edge when filtering: its last pixel, or its opposite side (a
// repeating texture).
// Fills the side x side square at (x0, y0) with one RGBA colour.
void fillRect(Image& img, uint32_t x0, uint32_t y0, uint32_t side, std::array<uint8_t, 4> c);

enum class Edge { Clamp, Wrap };
// Any size: a box over the source pixels each target pixel covers (fractional at the ends) when
// shrinking, bilinear when growing. Separable.
Image resample(const Image& src, uint32_t width, uint32_t height, Edge edge = Edge::Clamp);

// The w x h block at (x, y); it must lie inside src.
Image crop(const Image& src, uint32_t x, uint32_t y, uint32_t w, uint32_t h);

}
