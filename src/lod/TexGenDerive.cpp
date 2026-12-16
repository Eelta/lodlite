#include "TexGenDerive.h"

#include "ImageIo.h"
#include "ImageOps.h"
#include "LodMaterials.h"
#include "TexGenTextures.h"
#include "util/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>

namespace lodlite::lod {

namespace {
	constexpr uint32_t kSide = 48;     // comparison size: every grid of 1-4 tiles a side divides it
	constexpr uint32_t kAlphaSide = 256;  // the shipped copy's alpha is read at this size or larger: cut-outs survive
	constexpr int kMaxTiles = 4;
	// A finer grid, or one more file, must fit clearly better: smaller cells correlate better by
	// themselves (less detail), and each cell picking its own file fits noise.
	constexpr float kGridPenalty = 0.01f;    // per extra tile a side
	constexpr float kSourcePenalty = 0.03f;  // per file beyond the first
	constexpr float kTieMargin = 0.01f;      // a later candidate must fit a cell this much better to replace an earlier one
	// Tint search: the range TexGen's own rule files use (gamma 0.9-2.1, brightness -5-96).
	constexpr float kGammaMin = 0.8f, kGammaStep = 0.02f;
	constexpr int kGammaSteps = 70;  // to 2.2
	constexpr int kBrightnessMin = -16, kBrightnessMax = 100;

	bool candidateFolder(std::string_view p)
	{
		// textures\pbr\: the PBR versions, which a build picks for a source by itself (TexGenTextures).
		return !isLodTexture(p) && !p.starts_with("textures\\pbr\\") && !p.starts_with("textures\\terrain\\") &&
			!p.starts_with("textures\\dyndolod\\");
	}

	// A cell against a tile, per colour channel: what the best linear fit leaves unexplained, as a
	// fraction of the cell's spread (0: same, 1: unrelated). A negative correlation counts as
	// unrelated: no tint inverts.
	float residual(const render::Image& cell, const render::Image& tile)
	{
		float total = 0;
		const double n = double(cell.width) * cell.height;
		for (int c = 0; c < 3; ++c) {
			double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
			for (size_t i = 0; i < cell.rgba.size(); i += 4) {
				const double x = tile.rgba[i + c], y = cell.rgba[i + c];
				sx += x, sy += y, sxx += x * x, syy += y * y, sxy += x * y;
			}
			const double vx = sxx - sx * sx / n, vy = syy - sy * sy / n, cxy = sxy - sx * sy / n;
			if (vy < 1e-6 * n) {  // flat cell: only its mean matters
				total += static_cast<float>(std::min(1.0, std::abs(sx - sy) / n / 64.0));
				continue;
			}
			const double r2 = vx > 1e-6 * n && cxy > 0 ? std::min(cxy * cxy / (vx * vy), 1.0) : 0.0;
			total += static_cast<float>(std::sqrt(1 - r2));
		}
		return total / 3;
	}

	// TexGen's tint for a tile (texGenTint, one brightness for the three channels): gamma per
	// channel by search, brightness from the median offset, twice; returns the mean absolute error.
	float fitTint(const render::Image& cell, const render::Image& tile, TexGenTile& t)
	{
		auto channelError = [&](int c, float g, int b) {
			std::array<uint8_t, 256> lut;
			for (int v = 0; v < 256; ++v)
				lut[v] = texGenTint(v, g, b);
			long e = 0;
			for (size_t i = 0; i < cell.rgba.size(); i += 4)
				e += std::abs(int(lut[tile.rgba[i + c]]) - int(cell.rgba[i + c]));
			return e;
		};
		t.brightness = 0;
		for (int pass = 0; pass < 2; ++pass) {
			for (int c = 0; c < 3; ++c) {
				long best = std::numeric_limits<long>::max();
				for (int k = 0; k <= kGammaSteps; ++k) {
					const float g = kGammaMin + kGammaStep * k;
					if (const long e = channelError(c, g, t.brightness); e < best) {
						best = e;
						t.gamma[c] = g;
					}
				}
			}
			std::vector<int> d;
			for (size_t i = 0; i < cell.rgba.size(); i += 4)
				for (int c = 0; c < 3; ++c)
					d.push_back(int(cell.rgba[i + c]) - int(texGenTint(tile.rgba[i + c], t.gamma[c], 0)));
			std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
			t.brightness = std::clamp(d[d.size() / 2], kBrightnessMin, kBrightnessMax);
		}
		long e = 0;
		for (int c = 0; c < 3; ++c)
			e += channelError(c, t.gamma[c], t.brightness);
		return static_cast<float>(e / (3.0 * cell.width * cell.height));
	}
}

TexGenDeriver::TexGenDeriver(const vfs::AssetSource& assets) : assets_(assets)
{
	assets.listFiles("textures", [&](const std::string& p) {
		if (p.ends_with(".dds") && !p.ends_with("_n.dds") && candidateFolder(p))
			byStem_[std::string(fileStem(p))].push_back(p);
	});
}

std::vector<std::string> TexGenDeriver::nameCandidates(std::string_view dest) const
{
	std::string_view base = fileStem(dest);
	for (std::string_view suffix : {"_reallod", "reallod", "_lod", "lod"})
		if (base.ends_with(suffix)) {
			base.remove_suffix(suffix.size());
			break;
		}
	std::vector<std::string> out;
	if (base.empty())
		return out;
	// rocks01a, not rocks01_n / _p (maps of another kind)
	auto variant = [&](std::string_view stem) {
		return stem.size() <= base.size() + 3 &&
			std::ranges::all_of(stem.substr(base.size()), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
	};
	for (auto it = byStem_.lower_bound(base); it != byStem_.end() && it->first.starts_with(base) && out.size() < 16; ++it)
		if (variant(it->first))
			out.insert(out.end(), it->second.begin(), it->second.end());
	// derive keeps the first of equally good fits
	std::ranges::stable_sort(out, [&](const std::string& a, const std::string& b) {
		const bool ea = fileStem(a) == base, eb = fileStem(b) == base;
		return ea != eb ? ea : std::ranges::count(a, '\\') < std::ranges::count(b, '\\');
	});
	return out;
}

const TexGenDeriver::Shipped* TexGenDeriver::shipped(std::string_view dest)
{
	if (auto it = shipped_.find(dest); it != shipped_.end())
		return it->second ? &*it->second : nullptr;
	std::optional<Shipped> s;
	if (const auto bytes = assets_.read(dest))
		if (const auto size = render::ddsSize(*bytes))
			if (const auto img = render::loadDds(*bytes, kAlphaSide)) {
				s.emplace();
				s->image = render::resample(*img, kSide, kSide);
				s->width = std::max(1.0f, std::round(float((*size)[0]) / kTexGenBaseSize));
				s->height = std::max(1.0f, std::round(float((*size)[1]) / kTexGenBaseSize));
				for (size_t i = 3; i < img->rgba.size() && !s->alpha; i += 4)
					s->alpha = img->rgba[i] < 128;
			}
	auto& slot = shipped_[std::string(dest)] = std::move(s);
	return slot ? &*slot : nullptr;
}

const render::Image* TexGenDeriver::lowestCopy(const std::string& path)
{
	if (auto it = images_.find(path); it != images_.end())
		return it->second ? &*it->second : nullptr;
	std::vector<uint8_t> last;
	assets_.forEachCopy(path, [&](const std::vector<uint8_t>& b) { last = b; });
	std::optional<render::Image> img;
	if (auto d = last.empty() ? std::nullopt : render::loadDds(last, kSide))
		img = render::resample(*d, kSide, kSide, render::Edge::Wrap);
	auto& slot = images_[path] = std::move(img);
	return slot ? &*slot : nullptr;
}

std::optional<DerivedTexGenRule> TexGenDeriver::derive(std::string_view dest, const std::vector<std::string>& candidates)
{
	const Shipped* target = shipped(dest);
	if (!target)
		return std::nullopt;
	struct Candidate {
		const std::string* name;
		const render::Image* image;
	};
	std::vector<Candidate> sources;
	for (auto& c : candidates)
		if (const render::Image* img = lowestCopy(c))
			sources.push_back({&c, img});
	if (sources.empty())
		return std::nullopt;

	struct Fit {
		int columns = 0, rows = 0;
		float score = std::numeric_limits<float>::max();
		std::vector<size_t> pick;  // candidate per cell, row major
	} best;
	for (int rows = 1; rows <= kMaxTiles; ++rows)
		for (int columns = 1; columns <= kMaxTiles; ++columns) {
			const uint32_t cw = kSide / columns, ch = kSide / rows;
			std::vector<render::Image> tiles;
			for (auto& s : sources)
				tiles.push_back(render::resample(*s.image, cw, ch));
			Fit f{columns, rows, 0, {}};
			for (int y = 0; y < rows; ++y)
				for (int x = 0; x < columns; ++x) {
					const render::Image cell = render::crop(target->image, x * cw, y * ch, cw, ch);
					size_t pick = 0;
					float r = std::numeric_limits<float>::max();
					for (size_t i = 0; i < tiles.size(); ++i)
						if (const float ri = residual(cell, tiles[i]); ri < r - (i ? kTieMargin : 0.f))
							r = ri, pick = i;
					f.score += r;
					f.pick.push_back(pick);
				}
			const size_t files = std::set(f.pick.begin(), f.pick.end()).size();
			f.score = f.score / (columns * rows) + kGridPenalty * (columns + rows - 2) + kSourcePenalty * float(files - 1);
			if (f.score < best.score)
				best = std::move(f);
		}

	DerivedTexGenRule d;
	d.columns = best.columns;
	d.rows = best.rows;
	d.rule.dest = std::string(dest);
	d.rule.width = target->width;
	d.rule.height = target->height;
	d.rule.alpha = target->alpha;
	const uint32_t cw = kSide / best.columns, ch = kSide / best.rows;
	d.rule.tiles.resize(best.pick.size());
	std::vector<Cell> cells;
	for (int y = 0; y < best.rows; ++y)
		for (int x = 0; x < best.columns; ++x) {
			const size_t i = size_t(y) * best.columns + x;
			const Candidate& s = sources[best.pick[i]];
			TexGenTile& t = d.rule.tiles[i];
			t.source = *s.name;
			t.w = d.rule.width / best.columns;
			t.h = d.rule.height / best.rows;
			t.x = x * t.w;
			t.y = y * t.h;
			cells.push_back({x * cw, y * ch, cw, ch, s.image, &t});
		}
	d.error = fitCells(target->image, cells);
	return d;
}

float TexGenDeriver::fitCells(const render::Image& target, const std::vector<Cell>& cells)
{
	// Each pixel shows the last cell covering it (tiles paint in order, as TexGenTextures does);
	// uncovered pixels keep the stitcher's grey fill.
	std::vector<int> owner(size_t(target.width) * target.height, -1);
	for (size_t i = 0; i < cells.size(); ++i)
		for (uint32_t y = cells[i].y; y < cells[i].y + cells[i].h; ++y)
			std::fill_n(owner.begin() + size_t(y) * target.width + cells[i].x, cells[i].w, int(i));
	double error = 0;
	for (size_t i = 0; i < cells.size(); ++i) {
		const Cell& c = cells[i];
		const render::Image tile = render::resample(*c.source, c.w, c.h);
		render::Image shown(c.w * c.h, 1), from(c.w * c.h, 1);  // the pixels this cell shows, gathered
		uint32_t n = 0;
		for (uint32_t y = 0; y < c.h; ++y)
			for (uint32_t x = 0; x < c.w; ++x)
				if (owner[size_t(c.y + y) * target.width + c.x + x] == int(i)) {
					std::copy_n(target.at(c.x + x, c.y + y), 4, shown.at(n, 0));
					std::copy_n(tile.at(x, y), 4, from.at(n++, 0));
				}
		if (!n)
			continue;
		shown.width = from.width = n;
		shown.rgba.resize(size_t(n) * 4);
		from.rgba.resize(size_t(n) * 4);
		error += n * double(fitTint(shown, from, *c.tile));
	}
	for (size_t p = 0; p < owner.size(); ++p)
		if (owner[p] < 0)
			for (int ch = 0; ch < 3; ++ch)
				error += std::abs(int(target.rgba[p * 4 + ch]) - 128) / 3.0;
	return owner.empty() ? 0.f : static_cast<float>(error / owner.size());
}

std::optional<float> TexGenDeriver::fitError(std::string_view dest, TexGenRule rule)
{
	const Shipped* target = shipped(dest);
	if (!target || rule.width <= 0 || rule.height <= 0)
		return std::nullopt;
	auto px = [](float v, float total) { return static_cast<uint32_t>(std::clamp(std::lround(v / total * kSide), 0l, long(kSide))); };
	std::vector<Cell> cells;
	for (auto& t : rule.tiles) {
		const render::Image* src = lowestCopy(t.source);
		if (!src)
			return std::nullopt;
		const uint32_t x0 = px(t.x, rule.width), y0 = px(t.y, rule.height), x1 = px(t.x + t.w, rule.width), y1 = px(t.y + t.h, rule.height);
		if (x1 > x0 && y1 > y0)
			cells.push_back({x0, y0, x1 - x0, y1 - y0, src, &t});
	}
	return fitCells(target->image, cells);
}

}
