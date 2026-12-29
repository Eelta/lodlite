#include "TerrainBake.h"

#include "TerrainTile.h"
#include "ImageIo.h"
#include "vfs/AssetSource.h"
#include "world/Terrain.h"
#include "world/TerrainLayers.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace lodlite::lod {

namespace {
	using Rgb = std::array<float, 3>;
	using render::Edge;
	constexpr float kCell = world::Terrain::kCellSize, kStep = world::Terrain::kStep;
	constexpr int kQuadrant = world::TerrainLayers::kQuadrantSteps, kAlpha = world::TerrainLayers::kAlphaGrid;

	float opacity(const std::array<uint8_t, kAlpha * kAlpha>& o, float x, float y)
	{
		const int ix = std::clamp(int(x), 0, kAlpha - 2), iy = std::clamp(int(y), 0, kAlpha - 2);
		const float fx = std::clamp(x - float(ix), 0.0f, 1.0f), fy = std::clamp(y - float(iy), 0.0f, 1.0f);
		const auto at = [&](int i, int j) { return float(o[size_t(j * kAlpha + i)]) / 255.0f; };
		return (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
	}

	// A material's levels for this tile (all its pixels read the same level).
	struct TileMaterial {
		std::shared_ptr<const render::LinearImage> diffuse, normal, ao;
		bool pbr = false;
	};

	float dot(const Rgb& a, const Rgb& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
	Rgb cross(const Rgb& a, const Rgb& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
	Rgb normalized(const Rgb& a)
	{
		const float l = std::sqrt(dot(a, a));
		return l > 0 ? Rgb{a[0] / l, a[1] / l, a[2] / l} : Rgb{0, 1, 0};
	}

	// PenguLOD TerrainMaterials.Normal: a tangent-space detail normal (x east, y south: DirectX
	// terrain UVs run east / south) laid on the slope normal; both in and out east / up / north.
	Rgb withDetail(const Rgb& slope, const Rgb& detail, float strength)
	{
		if (strength <= 0)
			return slope;
		const Rgb n = normalized({slope[0], slope[2], slope[1]});  // east / north / up
		const Rgb tangent = normalized({n[2], 0, -n[0]});
		const Rgb south = normalized(cross(n, tangent));
		const float up = std::max(0.001f, detail[2]);
		Rgb out;
		for (size_t k = 0; k < 3; ++k)
			out[k] = tangent[k] * detail[0] * strength - south[k] * detail[1] * strength + n[k] * up;
		if (dot(out, out) < 1e-8f)
			out = n;
		out = normalized(out);
		return {out[0], out[2], out[1]};
	}

	void storeNormal(uint8_t* o, const Rgb& n)
	{
		for (size_t k = 0; k < 3; ++k)
			o[k] = uint8_t(std::clamp(std::lround((n[k] + 1) * 127.5f), 0L, 255L));
		o[3] = 255;
	}

	// The node's LAND vertex heights with a margin for the slope's reach (NaN: no LAND), bilinear
	// as Terrain::height.
	class HeightPatch {
	public:
		HeightPatch(const world::Terrain& terrain, int x0, int y0, int level, int margin)
			: gx0_(x0 * (kGrid - 1) - margin), gy0_(y0 * (kGrid - 1) - margin), n_(level * (kGrid - 1) + 1 + 2 * margin), h_(terrain.heightGrid(gx0_, gy0_, n_))
		{
		}
		float at(float x, float y) const  // kNone where a corner has no LAND
		{
			const float gx = x / kStep - float(gx0_), gy = y / kStep - float(gy0_);
			const int ix = std::clamp(int(std::floor(gx)), 0, n_ - 2), iy = std::clamp(int(std::floor(gy)), 0, n_ - 2);
			const float fx = gx - float(ix), fy = gy - float(iy);
			const float* r0 = &h_[size_t(iy) * size_t(n_) + size_t(ix)];
			const float* r1 = r0 + n_;
			if (std::isnan(r0[0]) || std::isnan(r0[1]) || std::isnan(r1[0]) || std::isnan(r1[1]))
				return kNone;
			return (r0[0] * (1 - fx) + r0[1] * fx) * (1 - fy) + (r1[0] * (1 - fx) + r1[1] * fx) * fy;
		}
		static constexpr float kNone = std::numeric_limits<float>::quiet_NaN();

	private:
		static constexpr int kGrid = world::Terrain::kGrid;
		int gx0_, gy0_, n_;
		std::vector<float> h_;
	};

	// A quadrant's materials, resolved once per tile.
	struct QuadrantMaterials {
		const TileMaterial* base = nullptr;  // the default when the quadrant has none
		std::vector<const TileMaterial*> alpha;  // as world::LandQuadrant::alpha
	};
}

struct TerrainTextureCache::Entry {
	std::mutex mutex;
	bool probed = false;
	uint32_t baseWidth = 0, baseHeight = 0;  // the top cut to at most 512 a side (PenguLOD); 0: not a readable DDS
	bool failed = false;  // a level could not be decoded
	std::map<int, std::shared_ptr<const render::LinearImage>> levels;  // null: that level failed
};

TerrainTextureCache::TerrainTextureCache(const vfs::AssetSource& assets) : assets_(assets) {}
TerrainTextureCache::~TerrainTextureCache() = default;

size_t TerrainTextureCache::unreadable() const
{
	std::lock_guard lock(mutex_);
	size_t n = 0;
	for (const auto& [k, e] : entries_) {
		std::lock_guard l(e->mutex);
		n += e->failed;
	}
	return n;
}

std::shared_ptr<const render::LinearImage> TerrainTextureCache::level(const std::string& path, bool color, float footprint)
{
	Entry* e;
	{
		std::lock_guard lock(mutex_);
		auto& slot = entries_[{path, color}];
		if (!slot)
			slot = std::make_unique<Entry>();
		e = slot.get();
	}
	std::lock_guard lock(e->mutex);
	std::optional<std::vector<uint8_t>> bytes;
	if (!e->probed) {
		e->probed = true;
		if (assets_.stamp(path))
			bytes = assets_.read(path);
		if (const auto size = bytes ? render::ddsSize(*bytes) : std::nullopt) {
			uint32_t w = (*size)[0], h = (*size)[1];
			while (w > 512 || h > 512)
				w = std::max(1u, w / 2), h = std::max(1u, h / 2);
			e->baseWidth = w, e->baseHeight = h;
		} else
			e->failed = bytes.has_value();  // present but not a DDS
	}
	if (!e->baseWidth)
		return nullptr;
	const int lod = int(std::floor(std::log2(std::max(1.0f, footprint * float(e->baseWidth)))));
	if (const auto it = e->levels.find(lod); it != e->levels.end())
		return it->second;
	if (!bytes)
		bytes = assets_.read(path);
	const uint32_t tw = std::max(1u, e->baseWidth >> lod), th = std::max(1u, e->baseHeight >> lod);
	auto lv = bytes ? render::loadDdsLinear(*bytes, std::min(tw, th) * 4, color) : std::nullopt;
	if (!lv) {
		e->failed = true;
		return e->levels[lod] = nullptr;
	}
	++decodes_;
	while (lv->width > tw || lv->height > th)
		*lv = render::halve(*lv);
	return e->levels[lod] = std::make_shared<const render::LinearImage>(std::move(*lv));
}

int terrainBakeMargin(int level, const TerrainBakeConfig& cfg)
{
	const float footprint = float(level) * kCell / float(cfg.size);
	return int(std::ceil(std::max(kStep, footprint * 0.5f) / kStep)) + 1;
}

std::optional<TerrainTextures> bakeTerrainTextures(const TerrainBakeInputs& in, int level, int x0, int y0, const TerrainBakeConfig& cfg, TerrainBakeStats* stats)
{
	// Per cell of the node: its layers, or the installed tile texture standing in for it.
	std::vector<const world::LandCellLayers*> cells(size_t(level) * size_t(level));
	bool anyLand = false;
	for (int cy = 0; cy < level; ++cy)
		for (int cx = 0; cx < level; ++cx)
			anyLand |= (cells[size_t(cy) * size_t(level) + size_t(cx)] = in.layers.cell(x0 + cx, y0 + cy)) != nullptr;
	if (!anyLand && !in.terrain.hasWater(x0, y0, level))
		return std::nullopt;

	const uint32_t size = anyLand ? cfg.size : std::min(cfg.size, 64u);
	const float span = float(level) * kCell, footprint = span / float(size);
	const float texFootprint = footprint * cfg.repeatsPerCell / kCell;  // texture widths a pixel covers
	TerrainBakeStats local;

	std::unordered_map<uint32_t, TileMaterial> materials;
	const auto load = [&](const TerrainMaterial& m) {
		TileMaterial t{in.textures.level(m.diffuse, true, texFootprint), nullptr, nullptr, m.pbr};
		if (cfg.normalStrength > 0 && !m.normal.empty())
			t.normal = in.textures.level(m.normal, false, texFootprint);
		if (t.pbr && !m.ao.empty() && cfg.occlusionStrength > 0)
			t.ao = in.textures.level(m.ao, false, texFootprint);
		return t;
	};
	const TileMaterial fallback = load(in.fallback);
	const auto material = [&](uint32_t id) -> const TileMaterial* {
		if (!id)
			return &fallback;
		auto it = materials.find(id);
		if (it == materials.end()) {
			auto t = load(resolveTerrainMaterial(in.model, in.assets, id, in.fallback).material);
			it = materials.emplace(id, t.diffuse ? std::move(t) : fallback).first;
		}
		return &it->second;
	};
	const auto color = [&](const TileMaterial& m, float u, float v) -> Rgb {
		if (!m.diffuse)
			return {0.2f, 0.2f, 0.2f};
		Rgb c = render::sampleBilinear(*m.diffuse, u, v, Edge::Wrap);
		if (m.pbr) {
			const float occlusion = m.ao ? render::sampleBilinear(*m.ao, u, v, Edge::Wrap)[2] : 1.0f;
			const float k = cfg.pbrScale * (1 - cfg.occlusionStrength * (1 - occlusion));
			for (float& ch : c)
				ch = std::pow(ch, cfg.pbrGamma) * k;
		}
		return c;
	};
	// The material's normal map as PenguLOD reads it: (rgb * 255 - 128) / 127, up kept >= 0.
	const auto detail = [&](const TileMaterial& m, float u, float v) -> Rgb {
		if (!m.normal)
			return {0, 0, 1};
		const Rgb n = render::sampleBilinear(*m.normal, u, v, Edge::Wrap);
		return {(n[0] * 255 - 128) / 127, (n[1] * 255 - 128) / 127, std::max(0.0f, (n[2] * 255 - 128) / 127)};
	};

	struct Installed {
		std::shared_ptr<const render::LinearImage> texture, normal;
		int level = 0, x = 0, y = 0;
	};
	std::vector<Installed> installed(cells.size());
	std::vector<std::array<QuadrantMaterials, 4>> quadrants(cells.size());
	const auto mapLtex = [&](uint32_t id) -> uint32_t {
		if (!id || !in.ltexSwaps || in.ltexSwaps->empty())
			return id;
		const auto it = in.ltexSwaps->find(id);
		return it == in.ltexSwaps->end() ? id : it->second;
	};
	for (int cy = 0; cy < level; ++cy)
		for (int cx = 0; cx < level; ++cx) {
			const size_t i = size_t(cy) * size_t(level) + size_t(cx);
			if (const auto* cell = cells[i]) {
				for (size_t q = 0; q < 4; ++q) {
					quadrants[i][q].base = material(mapLtex(cell->quadrants[q].base));
					for (const auto& layer : cell->quadrants[q].alpha)
						quadrants[i][q].alpha.push_back(material(mapLtex(layer.texture)));
				}
				continue;
			}
			// The finest level whose tile is installed, as readTerrainLodBeyondLand.
			for (int l = in.tree.minLevel; l <= in.tree.maxLevel; l *= 2) {
				const auto t = in.tree.chunkOf({x0 + cx, y0 + cy}, l);
				const float fp = footprint / (float(l) * kCell);
				if (in.season != SeasonId::Default) {
					if (auto tex = in.textures.level(terrainTexturePath(in.world, l, t[0], t[1], false, in.season), true, fp)) {
						installed[i] = {std::move(tex), in.textures.level(terrainTexturePath(in.world, l, t[0], t[1], true, in.season), false, fp), l, t[0], t[1]};
						break;
					}
				}
				if (auto tex = in.textures.level(terrainTexturePath(in.world, l, t[0], t[1]), true, fp)) {
					installed[i] = {std::move(tex), in.textures.level(terrainTexturePath(in.world, l, t[0], t[1], true), false, fp), l, t[0], t[1]};
					break;
				}
			}
		}

	// Slope by central differences (PenguLOD TerrainGeneration.Bake); one-sided where a side has no
	// LAND (PenguLOD reads the installed mesh's heights there), flat where neither has.
	const float step = std::max(kStep, footprint * 0.5f);
	const HeightPatch heights(in.terrain, x0, y0, level, terrainBakeMargin(level, cfg));
	const auto slope = [&](float wx, float wy) -> Rgb {
		const float h = heights.at(wx, wy);
		if (std::isnan(h))
			return {0, 1, 0};
		const auto derivative = [&](float ax, float ay, float bx, float by) {  // along a - b
			const float ha = heights.at(ax, ay), hb = heights.at(bx, by);
			const bool hasA = !std::isnan(ha), hasB = !std::isnan(hb);
			return hasA || hasB ? ((hasA ? ha : h) - (hasB ? hb : h)) / (step * float(int(hasA) + int(hasB))) : 0.0f;
		};
		return normalized({-derivative(wx + step, wy, wx - step, wy), 1, -derivative(wx, wy + step, wx, wy - step)});
	};

	TerrainTextures out{render::Image(size, size), render::Image(size, size), std::vector<TerrainPixel>(size_t(size) * size, TerrainPixel::Default)};
	for (uint32_t py = 0; py < size; ++py) {
		const float wy = float(y0) * kCell + span - (float(py) + 0.5f) * footprint;
		const int cy = std::clamp(int(std::floor(wy / kCell)) - y0, 0, level - 1);
		const float vy = (wy - float(y0 + cy) * kCell) / kStep, v = -wy / kCell * cfg.repeatsPerCell;
		const float qy = vy >= kQuadrant ? vy - kQuadrant : vy;
		for (uint32_t px = 0; px < size; ++px) {
			const float wx = float(x0) * kCell + (float(px) + 0.5f) * footprint;
			const int cx = std::clamp(int(std::floor(wx / kCell)) - x0, 0, level - 1);
			const size_t ci = size_t(cy) * size_t(level) + size_t(cx);
			Rgb c{};
			if (const auto* cell = cells[ci]) {
				++local.landPixels;
				const float vx = (wx - float(x0 + cx) * kCell) / kStep, u = wx / kCell * cfg.repeatsPerCell;
				const size_t q = (vx >= kQuadrant ? 1 : 0) + (vy >= kQuadrant ? 2 : 0);
				const float qx = vx >= kQuadrant ? vx - kQuadrant : vx;
				const auto& layers = cell->quadrants[q].alpha;
				const auto& mats = quadrants[ci][q];
				float total = 0, pbr = 0;
				Rgb d{};
				for (size_t l = 0; l < layers.size(); ++l) {
					const float w = opacity(layers[l].opacity, qx, qy);
					if (w > 0) {
						const Rgb s = color(*mats.alpha[l], u, v), sd = detail(*mats.alpha[l], u, v);
						total += w;
						pbr += mats.alpha[l]->pbr ? w : 0;
						for (size_t k = 0; k < 3; ++k)
							c[k] += s[k] * w, d[k] += sd[k] * w;
					}
				}
				const float base = std::max(0.0f, 1 - total);
				local.defaultBasePixels += !cell->quadrants[q].base && base > 0.5f;
				if (base > 0) {
					const Rgb s = color(*mats.base, u, v), sd = detail(*mats.base, u, v);
					pbr += mats.base->pbr ? base : 0;
					for (size_t k = 0; k < 3; ++k)
						c[k] += s[k] * base, d[k] += sd[k] * base;
				}
				const float sum = std::max(1.0f, total);
				for (size_t k = 0; k < 3; ++k)
					c[k] /= sum, d[k] /= sum;
				storeNormal(out.normal.at(px, py), withDetail(slope(wx, wy), d, cfg.normalStrength));
				out.source[size_t(py) * size + px] = pbr >= 0.5f * (total + base) ? TerrainPixel::LandPbr : TerrainPixel::Land;
				if (!cell->colors.empty() && cfg.vertexColorStrength > 0) {
					const int ix = std::clamp(int(vx), 0, 31), iy = std::clamp(int(vy), 0, 31);
					const float fx = vx - float(ix), fy = vy - float(iy);
					const auto vc = [&](int i, int j, size_t k) { return float(cell->colors[(size_t(j) * 33 + size_t(i)) * 3 + k]) / 255.0f; };
					for (size_t k = 0; k < 3; ++k) {
						const float t = (vc(ix, iy, k) * (1 - fx) + vc(ix + 1, iy, k) * fx) * (1 - fy) + (vc(ix, iy + 1, k) * (1 - fx) + vc(ix + 1, iy + 1, k) * fx) * fy;
						c[k] *= 1 + (t - 1) * cfg.vertexColorStrength;
					}
				}
			} else if (const auto& inst = installed[ci]; inst.texture) {
				++local.installedPixels;
				const float iu = (wx / kCell - float(inst.x)) / float(inst.level), iv = 1 - (wy / kCell - float(inst.y)) / float(inst.level);
				c = render::sampleBilinear(*inst.texture, iu, iv, Edge::Clamp);
				Rgb n{0, 1, 0};
				if (inst.normal) {
					const Rgb e = render::sampleBilinear(*inst.normal, iu, iv, Edge::Clamp);
					n = normalized({e[0] * 2 - 1, e[1] * 2 - 1, e[2] * 2 - 1});
				}
				out.source[size_t(py) * size + px] = TerrainPixel::Installed;
				storeNormal(out.normal.at(px, py), n);
			} else {
				++local.defaultPixels;
				const float u = wx / kCell * cfg.repeatsPerCell;
				c = color(fallback, u, v);
				storeNormal(out.normal.at(px, py), withDetail({0, 1, 0}, detail(fallback, u, v), cfg.normalStrength));
			}
			uint8_t* o = out.diffuse.at(px, py);
			for (size_t k = 0; k < 3; ++k)
				o[k] = render::linearToSrgb8(c[k]);
			o[3] = 255;
		}
	}
	if (stats)
		*stats += local;
	return out;
}

}
