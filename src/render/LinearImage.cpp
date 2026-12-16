#include "LinearImage.h"

#include <algorithm>
#include <cmath>

namespace lodlite::render {

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

float srgbToLinear(uint8_t c)
{
	static const auto table = [] {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; ++i)
			t[size_t(i)] = srgbToLinear(float(i) / 255.0f);
		return t;
	}();
	return table[c];
}

uint8_t linearToSrgb8(float c)
{
	static constexpr int kSteps = 4096;
	static const auto table = [] {
		std::array<uint8_t, kSteps + 1> t{};
		for (int i = 0; i <= kSteps; ++i) {
			const float l = float(i) / kSteps;
			const float s = l <= 0.0031308f ? 12.92f * l : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
			t[size_t(i)] = uint8_t(std::clamp(std::lround(s * 255.0f), 0L, 255L));
		}
		return t;
	}();
	return table[size_t(std::lround(std::clamp(c, 0.0f, 1.0f) * kSteps))];
}

LinearImage halve(const LinearImage& s)
{
	LinearImage out{std::max(1u, s.width / 2), std::max(1u, s.height / 2), {}};
	out.pixels.resize(size_t(out.width) * out.height);
	for (uint32_t y = 0; y < out.height; ++y)
		for (uint32_t x = 0; x < out.width; ++x) {
			std::array<float, 3> sum{};
			for (uint32_t dy = 0; dy < 2; ++dy)
				for (uint32_t dx = 0; dx < 2; ++dx) {
					const auto& p = s.pixels[size_t(std::min(y * 2 + dy, s.height - 1)) * s.width + std::min(x * 2 + dx, s.width - 1)];
					for (size_t c = 0; c < 3; ++c)
						sum[c] += p[c];
				}
			for (size_t c = 0; c < 3; ++c)
				out.pixels[size_t(y) * out.width + x][c] = sum[c] * 0.25f;
		}
	return out;
}

std::array<float, 3> sampleBilinear(const LinearImage& img, float u, float v, Edge edge)
{
	const float fxw = u * float(img.width) - 0.5f, fyw = v * float(img.height) - 0.5f;
	const float flx = std::floor(fxw), fly = std::floor(fyw);
	const float fx = fxw - flx, fy = fyw - fly;
	const auto w = int64_t(img.width), h = int64_t(img.height);
	const auto wrapX = [&](int64_t x) { return edge == Edge::Wrap ? ((x % w) + w) % w : std::clamp<int64_t>(x, 0, w - 1); };
	const auto wrapY = [&](int64_t y) { return edge == Edge::Wrap ? ((y % h) + h) % h : std::clamp<int64_t>(y, 0, h - 1); };
	const int64_t x0 = wrapX(int64_t(flx)), x1 = wrapX(int64_t(flx) + 1), y0 = wrapY(int64_t(fly)), y1 = wrapY(int64_t(fly) + 1);
	const auto& a = img.pixels[size_t(y0 * w + x0)];
	const auto& b = img.pixels[size_t(y0 * w + x1)];
	const auto& c = img.pixels[size_t(y1 * w + x0)];
	const auto& d = img.pixels[size_t(y1 * w + x1)];
	std::array<float, 3> out;
	for (size_t k = 0; k < 3; ++k)
		out[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
	return out;
}

}
