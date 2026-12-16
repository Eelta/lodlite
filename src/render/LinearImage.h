#pragma once
// Float RGB images for bakers that blend colour in linear light (terrain LOD textures): colour
// textures in linear light, data textures as stored / 255. sRGB helpers shared with them.
#include "ImageOps.h"

#include <array>
#include <cstdint>
#include <vector>

namespace lodlite::render {

struct LinearImage {
	uint32_t width = 0, height = 0;
	std::vector<std::array<float, 3>> pixels;  // rows top to bottom
};

float srgbToLinear(float c);
float srgbToLinear(uint8_t c);  // table
uint8_t linearToSrgb8(float c);  // table over [0, 1] (4096 steps), clamped

// Half size, 2 x 2 box (at least 1 x 1; an odd last row / column is repeated).
LinearImage halve(const LinearImage& src);

// Bilinear at (u, v) in image widths / heights, texel centres at (i + 0.5) / size.
std::array<float, 3> sampleBilinear(const LinearImage& img, float u, float v, Edge edge);

}
