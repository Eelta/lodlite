#pragma once
// Data\LODSettings\<world>.lod: the engine's LOD quadtree for a world. Without the file the
// engine draws no LOD there. 16 bytes: south-west cell (int16 x, y), stride in cells (int32, the
// side of the tree), lowest and highest LOD level (int32). Chunks of level L sit at
// sw + k * L: a world whose south-west cell is not a multiple of 16 (MarkarthWorld, Sovngarde)
// has chunk names that are not multiples of their level.
#include "vfs/AssetSource.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace lodlite::lod {

struct LodSettings {
	int swX = 0, swY = 0;
	int stride = 0;  // 0: unbounded (no file read)
	int minLevel = 4, maxLevel = 32;

	// Lower-left cell of the level-L chunk that holds this cell.
	[[nodiscard]] std::array<int, 2> chunkOf(const std::array<int, 2>& cell, int level) const;
	// Inside the tree: cells outside it are never drawn as LOD.
	[[nodiscard]] bool covers(const std::array<int, 2>& cell) const;
	[[nodiscard]] bool hasLevel(int level) const { return level >= minLevel && level <= maxLevel; }
};

std::string lodSettingsPath(std::string_view worldEditorId);  // lodsettings\<world>.lod
std::optional<LodSettings> readLodSettings(const vfs::AssetSource& assets, std::string_view worldEditorId);

}
