#pragma once
// Snow and ash on object LOD. Full models get them at run time: a STAT's directional material
// (DNAM -> MATO) is projected onto its upward faces. The engine does the same for object LOD,
// by shape name (SkyrimSE.exe, the BTO loader): shapes named objsnow / objash (and -LargeRef) get
// the default objects SnowLODMaterial / AshLODMaterial (ash falls back to snow when a game has no
// ash), faces up to fLODSnowThresholdAngle:Terrain. The HD variants (objsnowHD, SnowLODMaterialHD,
// fHDLODSnowThresholdAngle) are not used: tried 2026-11-20 on full-texture snow shapes (flags2
// 0x80000021, as DynDOLOD writes them) and it put large white patches over mountains in game.
// There is no alpha-tested (passthru) snow shape.
//
// Which materials are snow or ash: the engine's LOD only has those two, and a MATO record has no
// type field, so its editor ID says it (SnowMaterialMountain1P, AshMaterialSolstheimMtns1P; moss,
// ice and sulfur materials stay bare). A material whose model has no shapes is switched off
// (Better Dynamic Snow gives glaciers bds_blankmaterial.nif). This matches DynDOLOD's choice on
// every snow and ash ref of this modlist.
#include "ObjectChunk.h"
#include "Seasons.h"

#include <unordered_map>

namespace lodlite::lod {

enum class Cover : uint8_t { None, Snow, Ash };

class CoverIndex {
public:
	// Classifies every MATO of the model once (reads the model of each snow or ash material).
	CoverIndex(const world::WorldModel& model, MeshCache& meshes);
	Cover of(const world::BaseObject& base) const;
	Cover of(const world::BaseObject& base, uint32_t refId, uint32_t baseId, const WinterSnowContext* winterSnow) const;
	size_t count(Cover c) const;

private:
	std::unordered_map<uint32_t, Cover> byMaterial_;
};

// Shape name stem for object LOD: obj, objsnow, objash (the writer appends -LargeRef).
const char* coverShapeName(Cover c);

}
