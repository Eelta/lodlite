#include "TreeBillboards.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace lodlite::lod {

namespace {
	std::array<float, 3> apply(const Mat3& m, const std::array<float, 3>& v)
	{
		return {m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2], m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
			m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]};
	}

	// Same tree, same value on every build: hashed from the rounded position.
	float treeBrightness(const TreeInstance& t, const BillboardStyle& style)
	{
		uint32_t h = 2166136261u;
		for (float f : t.pos)
			h = (h ^ static_cast<uint32_t>(static_cast<int32_t>(std::lround(f)))) * 16777619u;
		h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12;
		const float u = static_cast<float>(h >> 8) / 16777216.0f;  // 0..1
		return std::clamp(style.brightness + style.brightnessVariance * (2 * u - 1), 0.0f, 1.0f);
	}
}

bool wantsBillboard(const TreeImpostor& tree, float scale, const TreeLodRules& rules)
{
	return !tree.views.empty() && tree.views[0].rect.top * scale >= rules.minHeight;
}

std::vector<const TreeImpostor*> billboardSet(const std::vector<TreeInstance>& trees, TreeImpostorCache& cache, const TreeLodRules& rules)
{
	std::vector<const TreeImpostor*> out;
	std::unordered_set<const TreeImpostor*> seen;
	for (auto& t : trees)
		if (auto* imp = cache.get(t.model); imp && wantsBillboard(*imp, t.scale, rules) && seen.insert(imp).second)
			out.push_back(imp);
	return out;
}

BillboardStats appendBillboards(std::vector<nif::LodShape>& shapes, const std::vector<TreeInstance>& trees, const TreeImpostorCache& cache,
	const TreeAtlas& atlas, const BillboardStyle& style, const TreeLodRules& rules)
{
	BillboardStats st;
	size_t open[2] = {SIZE_MAX, SIZE_MAX};  // by large-ref state
	for (auto& t : trees) {
		const TreeImpostor* imp = cache.find(t.model);
		if (imp && !wantsBillboard(*imp, t.scale, rules)) {
			++st.small;
			continue;
		}
		if (!imp || !atlas.rect(*imp, 0)) {
			++st.skipped;
			continue;
		}
		++st.trees;
		const size_t quadCount = imp->views.size();
		size_t& slot = open[t.large];
		if (slot == SIZE_MAX || !nif::shapeHasRoom(shapes[slot], quadCount * 4, quadCount * 2)) {
			nif::LodShape s;
			s.name = "treepassthru";
			s.diffuse = style.diffuse;
			s.normal = style.normal;
			s.glow = style.diffuse;  // soft / rim light mask: the atlas itself, as DynDOLOD
			s.softLighting = style.softLighting;
			s.rimPower = style.rimPower;
			s.flags1 = style.flags1;
			s.flags2 = style.flags2;
			s.largeRef = t.large;
			shapes.push_back(std::move(s));
			slot = shapes.size() - 1;
		}
		auto& s = shapes[slot];
		const float grey = treeBrightness(t, style);
		for (size_t vi = 0; vi < quadCount; ++vi) {
			const auto& v = imp->views[vi];
			const AtlasRect* uv = atlas.rect(*imp, vi);
			const bool top = v.view.dir[2] < -0.5f;
			const auto right = v.view.right();
			// Plane through the origin (side views) or at the canopy height (top view), in
			// model space, then scaled, rotated and moved like the reference.
			auto corner = [&](float x, float y) {
				std::array<float, 3> p{right[0] * x + v.view.up[0] * y, right[1] * x + v.view.up[1] * y, right[2] * x + v.view.up[2] * y};
				if (top)
					p[2] = imp->topHeight;
				p = apply(t.rot, {p[0] * t.scale, p[1] * t.scale, p[2] * t.scale});
				return std::array<float, 3>{p[0] + t.pos[0], p[1] + t.pos[1], p[2] + t.pos[2]};
			};
			const uint32_t b = static_cast<uint32_t>(s.positions.size());
			const auto& r = v.rect;
			s.positions.push_back(corner(r.left, r.bottom));
			s.positions.push_back(corner(r.right, r.bottom));
			s.positions.push_back(corner(r.right, r.top));
			s.positions.push_back(corner(r.left, r.top));
			s.uvs.push_back({uv->u0, uv->v1});
			s.uvs.push_back({uv->u1, uv->v1});
			s.uvs.push_back({uv->u1, uv->v0});
			s.uvs.push_back({uv->u0, uv->v0});
			for (int k = 0; k < 4; ++k) {
				s.normals.push_back({0, 0, 1});  // as the engine-format billboards; lighting comes from the normal map
				s.colors.push_back({grey, grey, grey, 1});
			}
			s.triangles.push_back({b, b + 1, b + 2});
			s.triangles.push_back({b + 2, b + 3, b});
			s.segments.insert(s.segments.end(), 2, t.segment);
			++st.quads;
		}
	}
	return st;
}

}
