#pragma once
#include "esp/LoadOrder.h"
#include "world/Model.h"

namespace lodlite::world {

struct BuildStats {
	size_t plugins = 0;
	size_t baseRecords = 0;
	size_t refRecords = 0;
	size_t unresolved = 0;  // records whose master is not loaded
	double seconds = 0;
	std::vector<std::string> skippedGenerated;  // generator plugins whose records were ignored
	std::vector<std::string> worldOverrides;  // "Plugin.esp: Tamriel (N large refs)", load order
	size_t largeRefsOverridden = 0;  // listed large refs whose winning record is in a non-master plugin: not large
};

// Reads every plugin in parallel, then merges in load order (last record wins).
// Output of LOD/occlusion generators (DynDOLOD, xLODGen). Their records are skipped: LOD is
// rebuilt from the sources, never from a previous generator run.
bool isGeneratedLodPlugin(std::string_view pluginName);
// lodlite's own plugin (stand-ins for child-world objects, lod::StandIns): output, never input.
inline constexpr std::string_view kLodlitePluginName = "lodlite.esp";

WorldModel build(const esp::LoadOrder& lo, BuildStats* stats = nullptr);

// A TXST record's fields (EDID, TX00-TX07).
TextureSet readTextureSet(std::span<const uint8_t> recordData);

}
