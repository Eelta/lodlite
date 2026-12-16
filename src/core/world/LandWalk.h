#pragma once
// One plugin's terrain records of one worldspace, in file order: the WRLD record itself, each
// exterior CELL with its grid (XCLC) and each LAND, which sits in the children group of the CELL
// before it. Terrain (heights, water) and TerrainLayers (textures) read the same walk, so they
// agree on which LAND a cell has.
#include "esp/LoadOrder.h"

#include <array>
#include <cstdint>
#include <functional>

namespace lodlite::world {

inline uint64_t cellKey(int x, int y) { return (uint64_t(uint32_t(x)) << 32) | uint32_t(y); }

// LAND VHGT: float offset, 33 x 33 signed deltas (3 unused bytes may follow).
inline constexpr size_t kHeightsFieldSize = 4 + 33 * 33;

struct LandVisitor {
	std::function<void(const esp::RecordView&)> world;                     // the WRLD record (DNAM defaults)
	std::function<void(const esp::RecordView&, std::array<int, 2>)> cell;  // a non-deleted exterior CELL with a grid
	std::function<void(const esp::RecordView&, std::array<int, 2>)> land;  // a non-deleted LAND of such a CELL
};

// Unset visitor members are skipped.
void walkWorldLand(const esp::LoadOrder& lo, size_t idx, uint32_t worldId, const LandVisitor& visit);

}
