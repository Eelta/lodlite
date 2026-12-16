#pragma once
// LOD models made from full models, for objects no mod ships one for (logs, stumps, ore veins,
// Nordic platforms, ice floes: 6.5k Tamriel refs drew nothing past the loaded cells). The full
// model's solid shapes are simplified with meshoptimizer to the level's error, small detached
// parts pruned; each shape keeps its material, so the generated model is dressed and atlased like
// a shipped one. Shipped LOD models always win; this only fills the gaps.
#include "Nif.h"
#include "world/Model.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lodlite::lod {

struct AutoLodConfig {
	bool enabled = true;
	// Per level (4, 8, 16, 32): smallest object that gets a generated model (bounds diagonal x ref
	// scale, world units). Smaller ones are a few pixels at that distance.
	std::array<float, 4> minSize{512, 1024, 2048, 4096};
	// How far the simplified surface may move from the full one (model units). About a pixel at
	// the near edge of the level's band at 1080p.
	std::array<float, 4> maxError{12, 32, 96, 192};
	// Most triangles a generated model may keep, by the full model's largest dimension (model
	// units, solid shapes, vertices triangles use; ref scale is not counted: one generated model
	// serves every ref of the model, and the measured LOD sizes are model units too): the first
	// class whose maxSize it does not exceed, the last for larger ones. The error is doubled (up to
	// 8x) to get under it; when even 8x misses, the last class's budget (no lower than the earlier
	// flat one) still takes the 8x result, else the object gets no LOD at that level. Classes: the
	// 90th percentile of 2554 shipped LOD models per size class (DynDOLOD Resources SE + LOD Model
	// Library, measured for AnvilLOD).
	struct BudgetClass {
		float maxSize;
		std::array<uint32_t, 4> triangles;
	};
	std::array<BudgetClass, 3> budgets{{
		{1000, {400, 200, 150, 150}},
		{3000, {800, 450, 300, 200}},
		{8000, {2500, 1500, 650, 200}},
	}};
	uint32_t triangleBudget(int levelIdx, float size) const;

	uint64_t key() const;  // for input hashes: a change rebuilds the chunks that use generated models
};

// Base kinds that get a generated model when they have no shipped one. Trees have billboards;
// furniture, doors and the like are never object LOD.
bool autoLodCandidate(const world::BaseObject& base);

// Generated models live in MeshCache under a virtual path, so the chunk builder treats them like
// files: meshes\lodlite\auto\<level index>\<full model below meshes\>.
std::string autoLodPath(const std::string& fullModel, int levelIdx);
// (level index, full model path starting with meshes\) for a path made by autoLodPath; nullopt otherwise.
std::optional<std::pair<int, std::string>> parseAutoLodPath(const std::string& path);

// Simplified copy of a full model's solid shapes (lit, not decals, not alpha-blended) at the
// level's error. Empty when nothing solid is left or the budget cannot be met.
std::vector<nif::Mesh> simplifyModel(const std::vector<nif::Mesh>& full, int levelIdx, const AutoLodConfig& cfg);

}
