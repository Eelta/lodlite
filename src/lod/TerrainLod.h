#pragma once
// Terrain LOD of a world (6d): for each node of the LOD tree with LAND, the tile mesh
// (TerrainTile) and its diffuse and normal map (TerrainBake), written together: the mesh names
// textures\terrain\<world>\..., so a tile never ships with another tool's textures. Rebuilt per
// node when its inputs change: the heights and water of its cells and the ring the slope reads,
// their LAND layers and vertex colours, the files the landscape textures resolve to, the installed
// tiles under its cells without LAND, and the settings; lodlite\<world>.terrain keeps the keys of
// the last build. Nodes without LAND are left to the installed terrain LOD (6e).
#include "LodSettings.h"
#include "TerrainBake.h"
#include "TerrainTile.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace lodlite::vfs {
class AssetSource;
}
namespace lodlite::world {
struct WorldModel;
class Terrain;
class TerrainLayers;
}

namespace lodlite::lod {

struct TerrainLodConfig {
	TerrainTileConfig mesh;
	TerrainBakeConfig bake;  // its size: the finest level's textures
	uint32_t coarseSize = 256;  // texture side above the finest level (as xLODGen: 512 at level 4, 256 above)
	// High-resolution mode: levels above the tree's finest one halve with each level (bake.size,
	// /2, /4, ..., at least 32 px) instead of all taking coarseSize. It extends the key only when
	// true, so the default (false) keeps the legacy keys, outputs and incremental behavior.
	bool scaleCoarse = false;
	// Store terrain normal maps as two-channel BC5 instead of BC1 (keeps the slope's X/Y at 8 bits
	// each, twice the bytes). Opt-in; it extends the key only when true.
	bool normalBc5 = false;
	// Rebuild every tile even when its node key and files already match (--force /
	// --terrain-force). Deliberately NOT part of the key: after the forced rebake the next
	// ordinary run sees the same keys again and is a no-op.
	bool force = false;
	// The game ini's [Landscape] sDefaultLandDiffuseTexture / sDefaultLandNormalTexture (empty: not
	// set; defaultTerrainMaterial).
	std::string defaultDiffuse, defaultNormal;
	unsigned threads = 0;  // 0: one per hardware thread
};

struct TerrainLodInputs {
	const world::Terrain& terrain;
	const world::TerrainLayers& layers;
	const world::WorldModel& model;
	const vfs::AssetSource& assets;  // without lodlite's outputs (lod::openInputs)
	const LodSettings& tree;
	std::string world;  // editor ID
};

struct TerrainLodLevelStats {
	size_t nodes = 0;      // nodes with LAND
	size_t built = 0;      // inputs changed (or first build): written
	size_t unchanged = 0;  // same inputs as the last build: skipped
	size_t removed = 0;    // nodes of the last build that no longer have LAND: files deleted
	size_t vertices = 0;   // of the tiles built
};

struct TerrainLodStats {
	std::map<int, TerrainLodLevelStats> levels;
	TerrainBakeStats bake;  // of the tiles built
	size_t decodes = 0, unreadable = 0;  // TerrainTextureCache
	double seconds = 0;
};

// What the settings add to a world's inputs key (lod::worldLodSharedKey).
uint64_t terrainLodKey(const TerrainLodConfig& cfg);

// Builds the nodes whose inputs changed into out (meshes\terrain\<world>\, textures\terrain\<world>\)
// and deletes the files of nodes that no longer have LAND.
TerrainLodStats buildTerrainLod(const TerrainLodInputs& in, const std::filesystem::path& out, const TerrainLodConfig& cfg = {});

// Deletes the world's terrain LOD files and keys (terrain LOD switched off, world dropped); the
// number of files deleted.
size_t removeTerrainLod(const std::filesystem::path& out, std::string_view world);

// Every file of the last build is in place (true when there was none).
bool terrainLodPresent(const std::filesystem::path& out, std::string_view world);

}
