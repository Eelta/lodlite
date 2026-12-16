#pragma once
// Our per-reference LOD choices against another generator's, read from the LODGen export that
// DynDOLOD / xLODGen write (Edit Scripts\Export\LODGen_<game>_Export_<world>.txt: one line per
// reference with its full model and the LOD model used at each level). A witness, not a target:
// every difference is listed with our reason, and is either our bug or a place we choose better.
#include "LodModels.h"
#include "ObjectChunk.h"

#include <filesystem>
#include <map>

namespace lodlite::lod {

struct ExportRef {
	uint32_t id = 0;
	std::array<float, 3> pos{};
	std::string editorId;
	std::string full;                 // normalized (see oraclePath)
	std::array<std::string, 4> lod;   // levels 4, 8, 16, 32; normalized, empty: none
	bool large = false;
};

// Lower case, backslashes, no leading "meshes\": the form both sides are compared in.
std::string oraclePath(std::string_view p);

std::vector<ExportRef> readLodGenExport(const std::filesystem::path& file);

enum class DiffKind : uint8_t {
	Same,          // same LOD model (or neither has one)
	OtherModel,    // both draw it, with different models
	OnlyTheirs,    // they draw it, we do not (RefOutcome kind says why)
	OnlyOurs,      // we draw it, they do not
	TreeBillboard, // we draw our tree billboard, they a model
	NotOurs,       // no LOD candidate ref of ours at their place (generated plugin, deleted, other base)
};
const char* diffKindName(DiffKind k);

struct DiffRow {
	int level = 4;
	DiffKind kind{};
	uint32_t id = 0;
	const ExportRef* theirs = nullptr;
	std::optional<RefOutcome> ours;  // empty for NotOurs
	std::string theirModel;          // normalized
};

struct OracleDiff {
	std::vector<DiffRow> rows;  // every difference, by level then FormID
	std::map<std::pair<int, DiffKind>, size_t> counts;
	size_t exportRefs = 0;
	double seconds = 0;
};

OracleDiff diffAgainstExport(const world::WorldModel& model, uint32_t worldId, const std::vector<ExportRef>& theirs,
	const std::vector<int>& levels, const LodModelIndex* lodModels, const vfs::AssetSource& assets, MeshCache& meshes);

}
