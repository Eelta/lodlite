#pragma once
// Deterministic Base Object Swapper (`Data\*_SWAP.ini`) reader and applicator.
//
// Applies deterministic [References], [Transforms], [Forms], and [Forms|<Location/World>] swaps
// directly to WorldModel placements before static/mid-ring/dynamic LOD generation, so LOD matches
// BOS mods (Lightened Skyrim removals/repositioning, Blended Roads, Diverse Windmill Sails/Fences
// deterministic rules, FYX 3D Shack Kit, Bruma Aspen Consistency, etc.). Randomized rules
// (chance < 100%, multi-target pools, random transform ranges) are left untouched.

#include "esp/LoadOrder.h"
#include "vfs/AssetSource.h"
#include "world/Model.h"

#include <cstdint>

namespace lodlite::lod {

struct BosStats {
	size_t files = 0;
	size_t refSwaps = 0;
	size_t formSwaps = 0;
	size_t transforms = 0;
	size_t skippedRandom = 0;
};

// Hash of every `*_SWAP.ini` file in Data root (name + stamp), for worldLodSharedKey.
uint64_t bosSwapsKey(const vfs::AssetSource& assets);

// Applies deterministic BOS swaps in-place on `model`.
BosStats applyBosSwaps(world::WorldModel& model, const esp::LoadOrder& lo, const vfs::AssetSource& assets);

}
