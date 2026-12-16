#pragma once
#include <cstdint>
#include <vector>

namespace lodlite::render {

// 8-bit RGBA, rows top to bottom.
struct Image {
	uint32_t width = 0, height = 0;
	std::vector<uint8_t> rgba;

	Image() = default;
	Image(uint32_t w, uint32_t h) : width(w), height(h), rgba(size_t(w) * h * 4, 0) {}
	uint8_t* at(uint32_t x, uint32_t y) { return &rgba[(size_t(y) * width + x) * 4]; }
	const uint8_t* at(uint32_t x, uint32_t y) const { return &rgba[(size_t(y) * width + x) * 4]; }
};

// One float per pixel (depth), rows top to bottom.
struct FloatImage {
	uint32_t width = 0, height = 0;
	std::vector<float> data;
};

}
