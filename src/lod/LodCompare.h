#pragma once
// Renders two object-LOD chunk files (ours and a reference such as DynDOLOD's) with the same
// cameras and measures where they differ: surface only one side has, and brightness where both
// have something. Ground truth for chunk output without starting the game.
#include "ViewBaker.h"

#include <array>
#include <optional>
#include <vector>

namespace lodlite::lod {

// Per-pixel verdict of a view diff.
enum class PixelDiff : uint8_t { Empty, Same, OnlyTheirs, OnlyOurs, Darker, Brighter };

struct ChunkViewDiff {
	render::View view;
	render::ViewRect rect;
	render::Image theirs, ours, diff;  // lit renders and the colour-coded difference
	std::vector<PixelDiff> pixels;     // width x height, rows top to bottom
	size_t covered = 0, onlyTheirs = 0, onlyOurs = 0, darker = 0, brighter = 0;  // pixels (covered: either side)
	double lumTheirs = 0, lumOurs = 0;  // mean luminance where both sides cover
};

struct ChunkCompare {
	std::vector<ChunkViewDiff> views;  // chunkViews() order
	double score = 0;                  // differing pixels / covered pixels over all views
};

// Shapes holding tree LOD (billboards, atlases, 3D tree LOD): generators put trees in different
// files, so they are compared on their own.
bool isTreeShape(const nif::Mesh& m);

// Straight down, then four obliques (35 degrees down) from north, east, south and west.
std::vector<render::View> chunkViews();

// Both mesh sets in world units (as nif::readMeshes returns a .bto). Views cover the chunk's
// square and the heights zRange (min, max), so the two renders line up pixel for pixel; give
// the range the game can show (from the terrain) so the framing, and with it the pixel counts,
// does not change with either output. No zRange: the height of both sets.
ChunkCompare compareChunk(render::ViewBaker& baker, const std::vector<nif::Mesh>& theirs, const std::vector<nif::Mesh>& ours,
	const std::array<float, 3>& corner, int level, uint32_t size, const std::optional<std::array<float, 2>>& zRange = std::nullopt);

// World-space boxes {x0, y0, x1, y1} of the top view where at least minFraction of a cellPx
// square of pixels has this verdict.
std::vector<std::array<float, 4>> diffRegions(const ChunkViewDiff& top, PixelDiff kind, uint32_t cellPx, float minFraction);

// One row per view: theirs | ours | diff.
render::Image composite(const ChunkCompare& c);

}
