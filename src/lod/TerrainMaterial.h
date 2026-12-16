#pragma once
// Which texture files a landscape texture (LTEX) is drawn with in terrain LOD, as PenguLOD's
// TerrainMaterials picks them: the TXST diffuse (TX00) and normal (TX01); a diffuse under
// textures\pbr\ is PBR and takes its _rmaos for ambient occlusion. Anything missing: the default
// landscape texture, as the game shows a texture it cannot load. (PenguLOD can also draw an
// ordinary diffuse as its PBR twin; off by default there, left out here: the game draws the
// texture set's own files.)
#include <string>

namespace lodlite::vfs {
class AssetSource;
}
namespace lodlite::world {
struct WorldModel;
}

namespace lodlite::lod {

struct TerrainMaterial {
	std::string diffuse;  // texturesPath
	std::string normal;   // empty: none installed (the bake uses the surface slope alone)
	std::string ao;       // PBR _rmaos (occlusion in blue); empty: none
	bool pbr = false;
};

// Skyrim's unpainted LAND: the game ini's [Landscape] sDefaultLandDiffuseTexture /
// sDefaultLandNormalTexture (as written there; empty: not set), else textures\landscape\dirt02.
// The file as named, PBR or not (no twin: the game draws it).
TerrainMaterial defaultTerrainMaterial(const vfs::AssetSource& assets, const std::string& iniDiffuse = {}, const std::string& iniNormal = {});

enum class TerrainMaterialMissing {
	None,
	LandTexture,  // the LTEX is not loaded
	TextureSet,   // its TXST is not loaded, or it has none
	Diffuse,      // the TXST has no diffuse (TX00)
	File,         // the diffuse is not installed
};

struct ResolvedTerrainMaterial {
	TerrainMaterial material;  // the fallback when missing != None
	TerrainMaterialMissing missing = TerrainMaterialMissing::None;
};

// landTexture 0: the default material, not counted as missing.
ResolvedTerrainMaterial resolveTerrainMaterial(const world::WorldModel& model, const vfs::AssetSource& assets, uint32_t landTexture, const TerrainMaterial& fallback);

}
