#pragma once
// Occlusion data computed from the load order: which LOD blocks each exterior cell
// can see, as a TVDT (lod/OcclusionTree). The world is cut into square samples (4 per cell side:
// DynDOLOD's default quality), each holding two heights: the top (the highest LAND vertex or
// object LOD surface inside it) is looked from and looked at; the blocker (LAND only, or the top
// too with objectsBlock) hides what is behind it. A block is visible from a cell when a line from
// one of the cell's samples (the eyes) to one of the block's highest samples (the targets) passes
// no blocker on the way that stands above it by more than the clearance. The camera's own block is shown, other
// blocks farther than the radius (cells, round) are hidden. Cells without LAND take the installed
// terrain LOD's surface, raised to their water (the distant mountains and the sea the game draws
// there), the default land height where no tile is (the engine draws no land); with no tiles,
// they are flat at their water (the sea around the map: DynDOLOD's data fits it, the default land
// height does not). A node above the blocks is visible when one of its children is,
// as in the generators' data (every node of Occlusion.esp equals the OR of its children).
// Line-of-sight family as xLODGen / DynDOLOD occlusion and PenguLOD (credited in the README).
#include "LodSettings.h"
#include "OcclusionTree.h"
#include "world/Terrain.h"

#include <array>
#include <optional>
#include <span>
#include <cstdint>
#include <vector>

namespace lodlite::lod {

struct OcclusionSettings {
	int radiusCells = 100;      // DynDOLOD OcclusionRadius
	float clearance = 3072.0f;  // units a sample must stand above a line of sight to hide what is behind it
	float eyeHeight = 0.0f;     // added to the eye points (DynDOLOD OcclusionHeight)
	int targetPoints = 32;      // highest samples of a block tried as targets (0: all)
	int samplesPerCell = 4;     // per cell side, a power of two up to 32 (DynDOLOD quality 2: 4, 3: 16)
	// Ground of cells without LAND that no terrain LOD tile covers, and outside the world (none:
	// the world's default land height; with no tiles at all, the cells' water).
	std::optional<float> noLandHeight;
	bool objectsBlock = true;     // object LOD hides what is behind it (DynDOLOD's heightmap), else it only raises eyes and targets
	bool terrainLodWater = true;  // cells without LAND under terrain LOD: their water where it is above the tile
};

// A triangle mesh in world units (object LOD shapes, terrain LOD tiles).
struct OcclusionSurface {
	std::span<const std::array<float, 3>> positions;
	std::span<const std::array<uint32_t, 3>> triangles;
};

// Heights beyond LAND, all optional.
struct OcclusionHeights {
	std::vector<OcclusionSurface> objects;                   // object LOD
	std::vector<std::vector<OcclusionSurface>> terrainLod;  // terrain LOD tiles by level, coarse first (a finer tile replaces a coarser one)
};

// Highest points of square samples over a cell rectangle (samples per cell side, each the highest
// LAND vertex on or inside its square, raised by object LOD with addObjects); cells without LAND
// as OcclusionSettings says; outside the rectangle, noLandHeight or the world's default land height.
class OcclusionGrid {
public:
	static constexpr float kNoDefaultHeight = -14000.0f;  // when the world gives no default land height

	// cells {x0, y0, x1, y1}, inclusive. Throws when samplesPerCell is not a power of two up to 32.
	// terrainLod: OcclusionHeights::terrainLod (no surface: cells without LAND at their water).
	static OcclusionGrid fromTerrain(const world::Terrain& terrain, const std::array<int, 4>& cells, int samplesPerCell, std::optional<float> noLandHeight = {},
		std::span<const std::vector<OcclusionSurface>> terrainLod = {}, bool terrainLodWater = true);

	// Raises the tops (and the blockers too when blocking) to the surfaces of these meshes (world
	// units, e.g. the object LOD chunks of the world). Returns the samples raised.
	size_t addObjects(std::span<const OcclusionSurface> meshes, bool blocking);
	size_t terrainLodSamples() const { return terrainLodSamples_; }  // samples without LAND a terrain LOD tile covers

	int samplesPerCell() const { return spc_; }
	// Samples are counted from the south-west corner of cell (x0, y0).
	float blocker(int sx, int sy) const { return at(blocker_, sx, sy); }
	float top(int sx, int sy) const { return at(top_, sx, sy); }
	const std::array<int, 4>& cells() const { return cells_; }

private:
	std::array<int, 4> cells_{};
	int spc_ = 1, width_ = 0, height_ = 0;  // samples
	float outside_ = kNoDefaultHeight;
	std::vector<float> blocker_, top_;
	size_t terrainLodSamples_ = 0;
	std::optional<size_t> sampleAt(float x, float y) const;  // world units
	float at(const std::vector<float>& layer, int sx, int sy) const
	{
		return sx < 0 || sy < 0 || sx >= width_ || sy >= height_ ? outside_ : layer[size_t(sy) * width_ + sx];
	}
};

// TVDT for the cells of one world, over its LODSettings tree. Target points are gathered once;
// tvdt() is thread safe.
class OcclusionSolver {
public:
	// Throws when the tree has no TVDT layout (TvdtLayout::of) or the settings are out of range.
	// heights: object LOD and terrain LOD in world units (none: LAND and water only).
	OcclusionSolver(const world::Terrain& terrain, const LodSettings& tree, const OcclusionSettings& settings, const OcclusionHeights& heights = {});

	// The cell's TVDT (layout().byteCount() bytes).
	std::vector<uint8_t> tvdt(int cellX, int cellY) const;

	const TvdtLayout& layout() const { return layout_; }
	// Level-0 node holding a cell (negative or past side(0) outside the tree).
	std::array<int, 2> blockOf(int cellX, int cellY) const { return {(cellX - tree_.swX) >> 2, (cellY - tree_.swY) >> 2}; }  // floor
	// Top at a block's centre.
	float blockHeight(int bx, int by) const;
	size_t objectSamples() const { return objectSamples_; }          // samples raised by objects
	size_t terrainLodSamples() const { return grid_.terrainLodSamples(); }
	// Diagnostic: per level-0 node (y * side + x), the least clearance that would show it from
	// the cell (capped at cap; -FLT_MAX for its own block, NaN outside the radius).
	std::vector<float> clearances(int cellX, int cellY, float cap) const;
	// Cells from a cell's centre to a block's centre (the radius test).
	float blockDistance(int cellX, int cellY, int bx, int by) const;

private:
	struct Point {
		float x, y, h;  // samples from the grid's corner, height
	};
	std::vector<Point> samples(int cellX, int cellY) const;  // the cell's samples
	std::vector<Point> eyesOf(int cellX, int cellY) const;  // highest first
	// Least over eye-target pairs of the highest blocker above their line (-FLT_MAX when a pair
	// has nothing between). A line is given up once it is no better than cap or the best pair so
	// far (cap when none gets below it); returns at once when a pair gets to enough or below.
	float clearanceNeeded(const std::vector<Point>& eyes, const std::vector<Point>& targets, float cap, float enough) const;
	bool sees(const std::vector<Point>& eyes, const std::vector<Point>& targets) const;

	LodSettings tree_;
	TvdtLayout layout_;
	OcclusionSettings settings_;
	OcclusionGrid grid_;                       // the tree's cells
	size_t objectSamples_ = 0;
	std::vector<std::vector<Point>> targets_;  // per level-0 node (y * side + x), highest first
};

}
