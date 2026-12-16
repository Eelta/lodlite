#pragma once
// Occlusion data of exterior cells (CELL TVDT, MHDT) as a plugin stores it: the occlusion
// generators (xLODGen, DynDOLOD's Occlusion.esp) write it, the base game ships it. How TVDT's bits
// map to the LOD tree: lod/OcclusionTree. MHDT: float base height, then 32 x 32 steps of 128 units.
#include "esp/Plugin.h"

#include <cstdint>
#include <string>
#include <vector>

namespace lodlite::world {

struct CellOcclusion {
	int x = 0, y = 0;
	std::vector<uint8_t> tvdt, mhdt;  // empty when the record has none
};

struct WorldOcclusion {
	std::string plugin;      // the plugin that defines the worldspace (a master, or this one)
	uint32_t objectId = 0;   // its ID inside that plugin (low 24 bits)
	std::string editorId;    // from this plugin's WRLD record, when it has one
	std::vector<CellOcclusion> cells;  // exterior cells with TVDT or MHDT, in file order
};

// Every exterior cell of a plugin that carries TVDT or MHDT, per worldspace.
std::vector<WorldOcclusion> readOcclusion(const esp::Plugin& plugin);

}
