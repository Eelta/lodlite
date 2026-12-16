#include "LodCompare.h"
#include "util/Text.h"

#include <algorithm>
#include <cmath>

namespace lodlite::lod {

namespace {
	float lum(const uint8_t* p) { return (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f; }

	// Albedo lit by one fixed light (view space, up-right toward the camera) plus ambient, so
	// shape and normal differences show, not only colour.
	render::Image lit(const render::BakedView& b)
	{
		render::Image out(b.color.width, b.color.height);
		const float L[3]{0.30f, 0.60f, 0.74f};
		for (uint32_t y = 0; y < out.height; ++y)
			for (uint32_t x = 0; x < out.width; ++x) {
				const uint8_t* c = b.color.at(x, y);
				const uint8_t* n = b.normal.at(x, y);
				uint8_t* o = out.at(x, y);
				if (c[3] < 128) {
					o[0] = o[1] = o[2] = 0, o[3] = 0;
					continue;
				}
				float d = 0;
				for (int i = 0; i < 3; ++i)
					d += (n[i] / 255.0f * 2 - 1) * L[i];
				const float k = 0.35f + 0.65f * std::max(d, 0.0f);
				for (int i = 0; i < 3; ++i)
					o[i] = static_cast<uint8_t>(std::min(c[i] * k, 255.0f));
				o[3] = 255;
			}
		return out;
	}

	void put(uint8_t* p, uint8_t r, uint8_t g, uint8_t b) { p[0] = r, p[1] = g, p[2] = b, p[3] = 255; }
}

bool isTreeShape(const nif::Mesh& m)
{
	const std::string d = lower(m.material.textures[0]);
	return d.find("\\trees\\") != std::string::npos || d.find("lodgen") != std::string::npos;
}

std::vector<render::View> chunkViews()
{
	std::vector<render::View> v{{{0, 0, -1}, {0, 1, 0}}};
	const float el = 35.0f * 3.14159265f / 180.0f;
	for (int i = 0; i < 4; ++i) {
		const float az = (90.0f - 90.0f * i) * 3.14159265f / 180.0f;  // looking from N, E, S, W toward the centre
		const float cx = -std::cos(az), cy = -std::sin(az);
		v.push_back({{cx * std::cos(el), cy * std::cos(el), -std::sin(el)}, {cx * std::sin(el), cy * std::sin(el), std::cos(el)}});
	}
	return v;
}

ChunkCompare compareChunk(render::ViewBaker& baker, const std::vector<nif::Mesh>& theirs, const std::vector<nif::Mesh>& ours,
	const std::array<float, 3>& corner, int level, uint32_t size, const std::optional<std::array<float, 2>>& zRange)
{
	ChunkCompare out;
	float zmin = 1e30f, zmax = -1e30f;
	for (auto* set : {&theirs, &ours})
		for (auto& m : *set)
			for (auto& p : m.positions)
				zmin = std::min(zmin, p[2]), zmax = std::max(zmax, p[2]);
	if (zmin > zmax)
		return out;
	if (zRange)
		zmin = (*zRange)[0], zmax = (*zRange)[1];
	const float span = 4096.0f * level;
	render::BakeSettings bs;
	bs.maxSize = size;
	bs.supersample = 2;
	bs.dilatePasses = 0;
	bs.bounds = std::array<render::Vec3, 2>{render::Vec3{corner[0], corner[1], zmin}, render::Vec3{corner[0] + span, corner[1] + span, zmax}};
	const auto views = chunkViews();
	const auto bt = baker.bake(theirs, views, bs);
	const auto bo = baker.bake(ours, views, bs);
	size_t diffTotal = 0, coverTotal = 0;
	for (size_t i = 0; i < views.size(); ++i) {
		const auto* t = i < bt.size() ? &bt[i] : nullptr;
		const auto* o = i < bo.size() ? &bo[i] : nullptr;
		const auto* any = t ? t : o;
		if (!any)
			continue;
		ChunkViewDiff v;
		v.view = any->view, v.rect = any->rect;
		const uint32_t w = any->color.width, h = any->color.height;
		v.theirs = t ? lit(*t) : render::Image(w, h);
		v.ours = o ? lit(*o) : render::Image(w, h);
		v.diff = render::Image(w, h);
		v.pixels.assign(size_t(w) * h, PixelDiff::Empty);
		size_t both = 0;
		for (uint32_t y = 0; y < h; ++y)
			for (uint32_t x = 0; x < w; ++x) {
				const uint8_t* pt = v.theirs.at(x, y);
				const uint8_t* po = v.ours.at(x, y);
				uint8_t* pd = v.diff.at(x, y);
				const bool ct = pt[3] > 0, co = po[3] > 0;
				auto& k = v.pixels[size_t(y) * w + x];
				if (!ct && !co) {
					put(pd, 0, 0, 0);
					continue;
				}
				++v.covered;
				if (ct && !co) {
					k = PixelDiff::OnlyTheirs, ++v.onlyTheirs;
					put(pd, 255, 40, 40);
				} else if (!ct && co) {
					k = PixelDiff::OnlyOurs, ++v.onlyOurs;
					put(pd, 40, 120, 255);
				} else {
					const float lt = lum(pt), lo = lum(po);
					v.lumTheirs += lt, v.lumOurs += lo, ++both;
					const float rel = (lo - lt) / std::max(lt, 0.05f);
					if (rel < -0.25f)
						k = PixelDiff::Darker, ++v.darker, put(pd, 200, 0, 200);
					else if (rel > 0.25f)
						k = PixelDiff::Brighter, ++v.brighter, put(pd, 255, 210, 0);
					else {
						k = PixelDiff::Same;
						const uint8_t g = static_cast<uint8_t>(lt * 110);
						put(pd, g, g, g);
					}
				}
			}
		if (both)
			v.lumTheirs /= double(both), v.lumOurs /= double(both);
		diffTotal += v.onlyTheirs + v.onlyOurs + (v.darker + v.brighter) / 2;
		coverTotal += v.covered;
		out.views.push_back(std::move(v));
	}
	out.score = coverTotal ? double(diffTotal) / double(coverTotal) : 0;
	return out;
}

std::vector<std::array<float, 4>> diffRegions(const ChunkViewDiff& top, PixelDiff kind, uint32_t cellPx, float minFraction)
{
	std::vector<std::array<float, 4>> out;
	const uint32_t w = top.diff.width, h = top.diff.height;
	const float ux = (top.rect.right - top.rect.left) / w, uy = (top.rect.top - top.rect.bottom) / h;
	for (uint32_t cy = 0; cy < h; cy += cellPx)
		for (uint32_t cx = 0; cx < w; cx += cellPx) {
			size_t n = 0, hit = 0;
			for (uint32_t y = cy; y < std::min(h, cy + cellPx); ++y)
				for (uint32_t x = cx; x < std::min(w, cx + cellPx); ++x, ++n)
					hit += top.pixels[size_t(y) * w + x] == kind;
			if (n && float(hit) / float(n) >= minFraction) {
				const float x0 = top.rect.left + cx * ux, x1 = top.rect.left + std::min(w, cx + cellPx) * ux;
				const float y1 = top.rect.top - cy * uy, y0 = top.rect.top - std::min(h, cy + cellPx) * uy;
				out.push_back({x0, y0, x1, y1});
			}
		}
	return out;
}

render::Image composite(const ChunkCompare& c)
{
	constexpr uint32_t gap = 4;
	uint32_t W = 0, H = 0;
	for (auto& v : c.views)
		W = std::max(W, v.theirs.width * 3 + gap * 2), H += v.theirs.height + gap;
	render::Image out(std::max(W, 1u), std::max(H, 1u));
	for (auto& px : out.rgba)
		px = 255;
	uint32_t y0 = 0;
	for (auto& v : c.views) {
		const render::Image* cols[3]{&v.theirs, &v.ours, &v.diff};
		for (int k = 0; k < 3; ++k)
			for (uint32_t y = 0; y < v.theirs.height; ++y)
				for (uint32_t x = 0; x < v.theirs.width; ++x) {
					const uint8_t* s = cols[k]->at(x, y);
					uint8_t* d = out.at(k * (v.theirs.width + gap) + x, y0 + y);
					if (s[3] || k == 2)
						std::copy_n(s, 3, d), d[3] = 255;
					else
						d[0] = d[1] = d[2] = 40, d[3] = 255;  // empty: dark grey so the cut-out reads
				}
		y0 += v.theirs.height + gap;
	}
	return out;
}

}
