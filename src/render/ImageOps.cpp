#include "ImageOps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lodlite::render {

void dilate(const std::vector<Image*>& images, int passes)
{
	if (images.empty() || !images[0]->width)
		return;
	const uint32_t w = images[0]->width, h = images[0]->height;
	std::vector<uint8_t> filled(size_t(w) * h);
	for (size_t i = 0; i < filled.size(); ++i)
		filled[i] = images[0]->rgba[i * 4 + 3] > 0;

	std::vector<uint8_t> next;
	for (int pass = 0; pass < passes; ++pass) {
		next = filled;
		bool any = false;
		for (uint32_t y = 0; y < h; ++y)
			for (uint32_t x = 0; x < w; ++x) {
				if (filled[size_t(y) * w + x])
					continue;
				for (auto* img : images) {
					uint32_t sum[3]{}, n = 0;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx) {
							const int nx = int(x) + dx, ny = int(y) + dy;
							if (nx < 0 || ny < 0 || nx >= int(w) || ny >= int(h) || !filled[size_t(ny) * w + nx])
								continue;
							const uint8_t* p = img->at(nx, ny);
							sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], ++n;
						}
					if (!n)
						break;
					uint8_t* d = img->at(x, y);
					for (int c = 0; c < 3; ++c)
						d[c] = static_cast<uint8_t>(sum[c] / n);
					next[size_t(y) * w + x] = 1;
					any = true;
				}
			}
		filled.swap(next);
		if (!any)
			break;
	}

	for (auto* img : images) {
		uint64_t sum[3]{}, n = 0;
		for (size_t i = 0; i < filled.size(); ++i)
			if (images[0]->rgba[i * 4 + 3] > 0) {
				for (int c = 0; c < 3; ++c)
					sum[c] += img->rgba[i * 4 + c];
				++n;
			}
		if (!n)
			continue;
		for (size_t i = 0; i < filled.size(); ++i)
			if (!filled[i])
				for (int c = 0; c < 3; ++c)
					img->rgba[i * 4 + c] = static_cast<uint8_t>(sum[c] / n);
	}
}

Image hstack(const std::vector<const Image*>& images)
{
	uint32_t w = 0, h = 0;
	for (auto* i : images) {
		w += i->width;
		h = std::max(h, i->height);
	}
	Image out(w, h);
	uint32_t x0 = 0;
	for (auto* i : images) {
		for (uint32_t y = 0; y < i->height; ++y)
			std::copy_n(i->at(0, y), size_t(i->width) * 4, out.at(x0, y));
		x0 += i->width;
	}
	return out;
}


Image halve(const Image& src)
{
	Image dst(std::max(1u, src.width / 2), std::max(1u, src.height / 2));
	for (uint32_t y = 0; y < dst.height; ++y)
		for (uint32_t x = 0; x < dst.width; ++x) {
			const uint32_t x0 = std::min(x * 2, src.width - 1), x1 = std::min(x * 2 + 1, src.width - 1);
			const uint32_t y0 = std::min(y * 2, src.height - 1), y1 = std::min(y * 2 + 1, src.height - 1);
			for (int c = 0; c < 4; ++c)
				dst.at(x, y)[c] = static_cast<uint8_t>((src.at(x0, y0)[c] + src.at(x1, y0)[c] + src.at(x0, y1)[c] + src.at(x1, y1)[c] + 2) / 4);
		}
	return dst;
}

namespace {
	struct Tap {
		uint32_t index;
		float weight;
	};
	// Per target pixel along one axis: the source pixels it takes and their weights.
	std::vector<std::vector<Tap>> taps(uint32_t src, uint32_t dst, Edge edge)
	{
		auto at = [&](int64_t i) {
			const int64_t n = src;
			return static_cast<uint32_t>(edge == Edge::Wrap ? ((i % n) + n) % n : std::clamp<int64_t>(i, 0, n - 1));
		};
		std::vector<std::vector<Tap>> t(dst);
		const double scale = double(src) / dst;
		for (uint32_t d = 0; d < dst; ++d)
			if (scale >= 1.0) {
				const double a = d * scale, b = (d + 1) * scale;
				for (int64_t i = static_cast<int64_t>(std::floor(a)); i < b; ++i)
					if (const double w = std::min<double>(double(i + 1), b) - std::max<double>(double(i), a); w > 1e-9)
						t[d].push_back({at(i), static_cast<float>(w / scale)});
			} else {
				const double c = (d + 0.5) * scale - 0.5;
				const int64_t i = static_cast<int64_t>(std::floor(c));
				const float f = static_cast<float>(c - double(i));
				t[d].push_back({at(i), 1 - f});
				t[d].push_back({at(i + 1), f});
			}
		return t;
	}
}

Image resample(const Image& src, uint32_t width, uint32_t height, Edge edge)
{
	if (src.width == width && src.height == height)
		return src;
	const auto tx = taps(src.width, width, edge), ty = taps(src.height, height, edge);
	std::vector<float> rows(size_t(src.height) * width * 4);
	for (uint32_t y = 0; y < src.height; ++y)
		for (uint32_t x = 0; x < width; ++x) {
			float* o = &rows[(size_t(y) * width + x) * 4];
			for (auto [i, w] : tx[x]) {
				const uint8_t* p = src.at(i, y);
				for (int c = 0; c < 4; ++c)
					o[c] += p[c] * w;
			}
		}
	Image dst(width, height);
	for (uint32_t y = 0; y < height; ++y)
		for (uint32_t x = 0; x < width; ++x) {
			float acc[4]{};
			for (auto [i, w] : ty[y]) {
				const float* p = &rows[(size_t(i) * width + x) * 4];
				for (int c = 0; c < 4; ++c)
					acc[c] += p[c] * w;
			}
			for (int c = 0; c < 4; ++c)
				dst.at(x, y)[c] = static_cast<uint8_t>(std::clamp(std::lround(acc[c]), 0L, 255L));
		}
	return dst;
}

void fillRect(Image& img, uint32_t x0, uint32_t y0, uint32_t side, std::array<uint8_t, 4> c)
{
	for (uint32_t y = y0; y < y0 + side; ++y)
		for (uint32_t x = x0; x < x0 + side; ++x)
			std::memcpy(img.at(x, y), c.data(), 4);
}

Image crop(const Image& src, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
	Image r(w, h);
	for (uint32_t row = 0; row < h; ++row)
		std::copy_n(src.at(x, y + row), size_t(w) * 4, r.at(0, row));
	return r;
}

}
