#pragma once
// Incremental grass mesh LOD generator (_LOD0.nif / _LOD1.nif) for Community Shaders
// Grass Optimizations (and compatible CS forks such as Open Shaders and Bottled Shaders).
//
// Produces geometry-only LOD meshes under meshes\LOD\Grass\<stem>_LOD0.nif and _LOD1.nif
// that preserve the exact source grass shader, textures, PBR material, vertex format,
// normals, and wind vertex alpha — never modifying full grass NIFs or adding extra VRAM
// atlases — so they work identically across every Grass Optimizations version and fork.
#include "vfs/AssetSource.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lodlite::lod {

struct GrassLodStats {
	bool detected = false;      // Grass Optimizations shader files found in the VFS
	bool upToDate = false;      // manifest matched; nothing scanned or rebuilt
	size_t totalModels = 0;     // unique active GRAS NIFs found
	size_t builtLod0 = 0;       // _LOD0.nif files written this run
	size_t builtLod1 = 0;       // _LOD1.nif files written this run
	size_t keptLod0 = 0;        // _LOD0.nif files already up to date
	size_t keptLod1 = 0;        // _LOD1.nif files already up to date
	size_t shippedLod0 = 0;     // skipped because an input mod already ships _LOD0.nif
	size_t shippedLod1 = 0;     // skipped because an input mod already ships _LOD1.nif
	size_t skippedSmall = 0;    // already low-poly (< threshold)
	size_t skippedCollision = 0;  // distinct active grass NIFs sharing the same filename stem
	size_t skippedMissing = 0;  // GRAS MODL file not found in VFS
	size_t skippedInvalid = 0;  // unreadable, skinned, or multi-material NIF
	size_t removed = 0;         // stale output NIFs removed
	size_t sourceTris = 0;      // sum of source triangles across models with generated LODs
	size_t lod0Tris = 0;        // sum of _LOD0 triangles (falling back to source if not emitted)
	size_t lod1Tris = 0;        // sum of _LOD1 triangles (falling back to _LOD0/source if not emitted)
	double seconds = 0.0;
};

// True when Community Shaders Grass Optimizations (or a fork providing it) is installed in the VFS.
bool detectGrassOptimizations(const vfs::AssetSource& assets);

// Builds or incrementally updates meshes\LOD\Grass\*_LOD[0|1].nif in outDir when Grass Optimizations
// is detected (or forceEvenIfUndetected is true). Tracks generated files in lodlite\grasslod.manifest
// so removed grass mods or newly shipped author LODs are cleaned up automatically.
GrassLodStats buildGrassLod(const std::vector<std::pair<std::string, std::filesystem::path>>& pluginFiles,
	const vfs::AssetSource& assets, const std::filesystem::path& outDir, bool force = false,
	bool forceEvenIfUndetected = false);

// Deletes every file recorded in lodlite\grasslod.manifest and removes the manifest itself.
// Returns the number of output files removed.
size_t removeGrassLod(const std::filesystem::path& outDir);

}
