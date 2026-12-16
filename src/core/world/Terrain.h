#pragma once
// Exact terrain heights of one worldspace, from the winning LAND record of each cell (VHGT):
// 33 x 33 vertices per cell, 128 units apart, as the engine draws loaded cells; and the water
// surface of each cell (CELL XCLW, else the world's default water height, none when the cell
// has no water). Object LOD clips against the higher of the two; terrain LOD (M5) will be
// built from the same data.
#include "esp/LoadOrder.h"

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace lodlite::world {

class Terrain {
public:
	static constexpr int kGrid = 33;
	static constexpr float kCellSize = 4096.0f, kStep = 128.0f;

	// Generated LOD plugins (isGeneratedLodPlugin) are skipped like in world::build.
	static Terrain build(const esp::LoadOrder& lo, uint32_t worldId);

	// Height at a world position (bilinear in the grid quad); nullopt where no cell has LAND.
	std::optional<float> height(float x, float y) const;
	// Height of the LAND vertex (gx, gy) of the world's 128-unit lattice (cell c holds vertices
	// c * 32 .. c * 32 + 32): exact, also on a cell edge whose other cell has no LAND; nullopt
	// where neither has.
	std::optional<float> vertexHeight(int gx, int gy) const;
	// vertexHeight of the n x n vertices from (gx0, gy0), rows (y) major, NaN where no LAND; one
	// cell lookup per cell instead of per vertex.
	std::vector<float> heightGrid(int gx0, int gy0, int n) const;
	// Some cell of x..x+n-1, y..y+n-1 has LAND.
	bool hasLand(int x, int y, int n = 1) const;
	// Some cell of x..x+n-1, y..y+n-1 has an explicit CELL record.
	bool hasCell(int x, int y, int n = 1) const;
	// Some cell of x..x+n-1, y..y+n-1 has an explicit CELL record with water above the default ground
	// height (water-only LOD tiles with no LAND).
	bool hasWater(int x, int y, int n = 1) const;
	// WRLD DNAM default land height (what the engine shows where a cell has no LAND); nullopt
	// when no plugin gives one.
	std::optional<float> defaultHeight() const { return defaultLand_; }
	// Water surface height of cell (x, y); nullopt where the cell has no water.
	std::optional<float> cellWater(int x, int y) const;
	// Water surface height at a world position; nullopt where the cell has no water.
	std::optional<float> water(float x, float y) const;
	// Content hash of a cell's heights and water, for change detection; 0 when it has neither.
	uint64_t cellHash(int x, int y) const;
	// Smallest cell rectangle {x0, y0, x1, y1} holding every cell with LAND or a CELL record of its
	// own; every cell outside it has the same cellHash. x0 > x1 when there are none.
	const std::array<int, 4>& cellBounds() const { return bounds_; }
	// Lowest and highest surface (ground or water above it) at the terrain vertices of the
	// cells x..x+n-1, y..y+n-1; nullopt when none of them has LAND.
	std::optional<std::array<float, 2>> heightRange(int x, int y, int n) const;
	size_t cells() const { return cells_.size(); }

private:
	struct Cell {
		std::array<float, kGrid * kGrid> h;  // row (y) major
		uint64_t hash = 0;
	};
	std::unordered_map<uint64_t, Cell> cells_;
	std::unordered_map<uint64_t, std::optional<float>> water_;  // cells with a CELL record: own water (nullopt: no water)
	std::optional<float> defaultWater_;                         // WRLD DNAM, for cells without their own
	std::optional<float> defaultLand_;                          // WRLD DNAM
	std::array<int, 4> bounds_{1, 1, 0, 0};                     // cellBounds
};

}
