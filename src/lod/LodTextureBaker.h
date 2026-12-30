#pragma once
// 3D high-to-low UV baker for shipped LOD texture sheets (textures\lod\*, textures\dlc01\lod\*,
// etc.) that have no TexGen 2D stitch rule — e.g. 3D-rendered city, bridge, Dwemer, stockade,
// wall, and multi-texture farmhouse sheets. Bakes the load order's active full-model diffuse and
// normal maps (including Community Shaders TruePBR tone curves and PGLite rules) directly onto
// each LOD mesh's UV coordinates via BVH raycasting, with shipped-copy fallback for any unhit
// region so no TexGen program or TexGen Output is required.
#include "LodMaterials.h"
#include "LodModels.h"
#include "PbrPatcher.h"
#include "vfs/AssetSource.h"
#include "world/Model.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace lodlite::render {
class Gpu;
}

namespace lodlite::lod {

inline constexpr uint32_t kMaxBakedLodTextureSize = 512;

struct BakedLodTextureStats {
	size_t written = 0, unchanged = 0, failed = 0, fallbackOnly = 0;
	std::vector<std::string> failedPaths;
	std::unordered_set<std::string> ready;  // generated paths (lower textures\lodlite\baked\...) present on disk
};

// One (LOD mesh, full mesh, MODS swaps) pair that contributes UV coverage to a LOD texture sheet.
struct BakeSourcePair {
	std::string lodPath;
	std::string fullModel;
	std::vector<TextureSwap> swaps;
	int lodRank = 2;  // 0 = _lod_0, 1 = _lod, 2 = _lod_1, 3 = _lod_2, 4 = _lod_3+
	uint64_t swapsHash = 0;
};

// Lazy, world-independent index mapping each bakeable shipped LOD texture (textures\lod\...) to
// every (LOD mesh, full mesh) pair across the active load order whose LOD mesh references it.
// Built at most once per run and shared across all worlds and seasons.
class BakedPairIndex {
public:
	void ensureBuilt(const world::WorldModel& model, const LodModelIndex& lodModels, const vfs::AssetSource& assets, unsigned threads);
	const std::vector<BakeSourcePair>* pairsFor(std::string_view dest) const;

private:
	mutable std::mutex mutex_;
	bool built_ = false;
	std::map<std::string, std::vector<BakeSourcePair>, std::less<>> byDest_;
};

// Bakes these shipped LOD texture sheets below 'out' (textures\lodlite\baked\... and _n.dds),
// capped at maxSize on the longer side while preserving aspect ratio.
// Incremental via <out>\lodlite\baked.manifest: every previously baked sheet is re-checked so
// texture pack swaps refresh it automatically without rebuilding unrelated chunks.
// untrackedAssets (optional): raw AssetSource used to build pairIndex and re-check entries from
// other worlds without polluting the current world's TrackingAssetSource .deps file.
BakedLodTextureStats writeBakedLodTextures(const std::set<std::string>& wanted, const world::WorldModel& model, const LodModelIndex& lodModels,
	const vfs::AssetSource& assets, const PbrPatcher* pbr, const std::filesystem::path& out, render::Gpu* gpu, unsigned threads,
	const PbrLodTone& tone, BakedPairIndex* pairIndex = nullptr, const vfs::AssetSource* untrackedAssets = nullptr,
	uint32_t maxSize = kMaxBakedLodTextureSize);

// Every baked LOD texture the manifest lists is in place (true when there is no manifest).
bool bakedLodTexturesPresent(const std::filesystem::path& out, const PbrLodTone& tone, uint32_t maxSize = kMaxBakedLodTextureSize);

// Deletes baked LOD textures whose generated path (lower textures\lodlite\baked\...) is not in inUse.
size_t removeUnusedBakedLodTextures(const std::filesystem::path& out, const std::set<std::string>& inUse);

}
