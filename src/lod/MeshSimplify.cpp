#include "MeshSimplify.h"

#include <algorithm>
#include <meshoptimizer.h>

namespace lodlite::lod {

namespace {
	SimplifiedMesh compactResult(size_t vertexCount, const std::vector<unsigned>& indices)
	{
		SimplifiedMesh r;
		r.remap.assign(vertexCount, SimplifiedMesh::kDropped);
		r.triangles.reserve(indices.size() / 3);
		for (size_t i = 0; i + 2 < indices.size(); i += 3) {
			std::array<uint32_t, 3> t{};
			for (int k = 0; k < 3; ++k) {
				uint32_t& v = r.remap[indices[i + k]];
				if (v == SimplifiedMesh::kDropped) {
					v = static_cast<uint32_t>(r.source.size());
					r.source.push_back(indices[i + k]);
				}
				t[k] = v;
			}
			r.triangles.push_back(t);
		}
		return r;
	}
}

SimplifiedMesh simplifyMesh(const std::vector<std::array<float, 3>>& positions, const std::vector<std::array<uint32_t, 3>>& triangles, float error, bool prune)
{
	if (positions.empty() || triangles.empty())
		return {};
	std::vector<unsigned> indices;
	indices.reserve(triangles.size() * 3);
	for (const auto& t : triangles)
		indices.insert(indices.end(), t.begin(), t.end());
	indices.resize(meshopt_simplify(indices.data(), indices.data(), indices.size(), positions.front().data(), positions.size(), sizeof(float) * 3, 0, error,
		meshopt_SimplifyErrorAbsolute | (prune ? meshopt_SimplifyPrune : 0), nullptr));
	return compactResult(positions.size(), indices);
}

SimplifiedMesh simplifyMeshForLod(const std::vector<std::array<float, 3>>& positions, const std::vector<std::array<uint32_t, 3>>& triangles,
	size_t targetTriangles, float error, bool allowSloppy)
{
	if (positions.empty() || triangles.empty())
		return {};
	std::vector<unsigned> indices;
	indices.reserve(triangles.size() * 3);
	for (const auto& t : triangles)
		indices.insert(indices.end(), t.begin(), t.end());

	const size_t targetIndices = targetTriangles > 0 ? std::min(indices.size(), targetTriangles * 3) : 0;
	const unsigned opts = meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPermissive;
	indices.resize(meshopt_simplify(indices.data(), indices.data(), indices.size(), positions.front().data(), positions.size(), sizeof(float) * 3,
		targetIndices, error, opts, nullptr));

	// When split vertices / disconnected planks stall topological simplification well above the
	// shape's budget, spatial clustering preserves the silhouette while hitting the budget.
	if (allowSloppy && targetIndices > 0 && indices.size() > targetIndices * 2) {
		const float scale = meshopt_simplifyScale(positions.front().data(), positions.size(), sizeof(float) * 3);
		const float baseRel = scale > 0.0f ? std::clamp(error / scale, 0.02f, 0.5f) : 0.1f;
		std::vector<unsigned> sloppy(indices.size());
		for (float rel : {baseRel, std::min(baseRel * 2.5f, 0.6f)}) {
			const size_t n = meshopt_simplifySloppy(sloppy.data(), indices.data(), indices.size(), positions.front().data(), positions.size(),
				sizeof(float) * 3, nullptr, targetIndices, rel, nullptr);
			if (n > 0 && n < indices.size()) {
				indices.assign(sloppy.begin(), sloppy.begin() + static_cast<ptrdiff_t>(n));
				if (indices.size() <= targetIndices * 2)
					break;
			}
		}
	}
	return compactResult(positions.size(), indices);
}

}
