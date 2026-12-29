#pragma once
// Terrain LOD textures (6b2 diffuse, 6c normals), ported from PenguLOD (GPL-3.0):
// TerrainSource.Surface (the LAND layer blend), TerrainTextures (linear-light texture levels),
// TerrainMaterials.Sample / Normal (PBR albedo, detail normals) and TerrainGeneration.Bake
// (the slope). Per pixel of a node's texture: the cell quadrant's alpha layers in
// layer order, each weighted by its bilinear opacity, the base texture under what is left, all
// divided by the total weight when the layers add up to more than one; then the vertex colours.
// Landscape textures repeat 24 times a cell and are read at the mip one pixel covers. A cell
// without LAND takes the installed terrain LOD texture of the finest level that has one (as
// PenguLOD; vanilla's tiles once ours replace xLODGen's), else the default landscape texture.
// Colour is blended in linear light and stored as sRGB. Normals are model space (R east, G up,
// B north, as the game's terrain LOD reads them): the slope of the LAND heights (central
// differences over max(128 u, half a pixel), one-sided next to cells without LAND) with the
// landscape normal maps' detail blended like the colour laid on it; cells without LAND take the
// installed tile's normal map (PenguLOD lerps it from the installed mesh's slope; we read no
// heights there), else straight up.
#include "LodSettings.h"
#include "Seasons.h"
#include "TerrainMaterial.h"
#include "Image.h"
#include "LinearImage.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lodlite::vfs {
class AssetSource;
}
namespace lodlite::world {
struct WorldModel;
class TerrainLayers;
class Terrain;
}

namespace lodlite::lod {

struct TerrainBakeConfig {
	uint32_t size = 512;           // texture side (PenguLOD's default)
	float repeatsPerCell = 24;     // landscape texture repeats over a cell side (PenguLOD, close to the game's)
	float vertexColorStrength = 1;
	float normalStrength = 1;  // landscape normal map detail on the slope (PenguLOD TerrainNormalStrength); 0: slope only
	// PBR albedo as terrain LOD should show it: pow(albedo, gamma) * scale * (1 - occlusion *
	// (1 - _rmaos ambient occlusion)) (PenguLOD TerrainMaterialSettings' form). gamma and scale are
	// fitted to the NS xLODGen terrain LOD textures at level 4 (`terraintile --textures 1` tone fit
	// over pixels mostly drawn from PBR textures); PenguLOD's 1.15 / 0.65 came out far too dark.
	float pbrGamma = 1.0f, pbrScale = 1.0f, occlusionStrength = 0.5f;
};

// Decoded texture levels, shared by the threads baking tiles. A tile reads its landscape textures
// far below their resolution (8 px wide at level 4), so only the levels asked for are kept. Each
// level comes from the texture's own mip 4x its size (or the top), averaged down in linear light
// (PenguLOD averages from the top cut to 512 px: nearly the same for less decoding).
class TerrainTextureCache {
public:
	explicit TerrainTextureCache(const vfs::AssetSource& assets);
	~TerrainTextureCache();

	// The level one pixel of footprint (in texture widths) reads; nullptr when the file is missing
	// or that level cannot be decoded. color: linear light, else data (value / 255).
	std::shared_ptr<const render::LinearImage> level(const std::string& path, bool color, float footprint);
	size_t decodes() const { return decodes_; }
	size_t unreadable() const;  // files of which a level asked for could not be read

private:
	struct Entry;
	const vfs::AssetSource& assets_;
	mutable std::mutex mutex_;
	std::map<std::pair<std::string, bool>, std::unique_ptr<Entry>> entries_;
	std::atomic<size_t> decodes_{0};
};

struct TerrainBakeInputs {
	const world::TerrainLayers& layers;
	const world::Terrain& terrain;  // heights for the slope
	const world::WorldModel& model;
	const vfs::AssetSource& assets;
	const LodSettings& tree;  // finds the installed tiles cells without LAND take
	std::string world;
	TerrainMaterial fallback;  // defaultTerrainMaterial
	TerrainTextureCache& textures;
	SeasonId season = SeasonId::Default;
	const std::unordered_map<uint32_t, uint32_t>* ltexSwaps = nullptr;  // Seasons LTEX -> LTEX swaps
};

struct TerrainBakeStats {
	size_t landPixels = 0, installedPixels = 0, defaultPixels = 0;
	size_t defaultBasePixels = 0;  // LAND pixels mostly drawn with the default texture as their quadrant has no base (BTXT)

	TerrainBakeStats& operator+=(const TerrainBakeStats& o)
	{
		landPixels += o.landPixels, installedPixels += o.installedPixels, defaultPixels += o.defaultPixels, defaultBasePixels += o.defaultBasePixels;
		return *this;
	}
};

// Where a baked pixel comes from.
enum class TerrainPixel : uint8_t {
	Land,       // the LAND layers
	LandPbr,    // the LAND layers, PBR textures carrying at least half the weight
	Installed,  // no LAND: the installed tile
	Default,    // no LAND, no installed tile: the default land texture
};

struct TerrainTextures {
	render::Image diffuse, normal;
	std::vector<TerrainPixel> source;  // per pixel
};

// LAND vertices past the node's edge its slope reads (keys of baked nodes cover them too).
int terrainBakeMargin(int level, const TerrainBakeConfig& cfg = {});

// The node's (level, x, y: its corner cell) diffuse and normal map, size x size, rows north first
// (the tile mesh's v runs down); nullopt when no cell of the node has LAND (the installed tiles
// stay). Safe from several threads at once.
std::optional<TerrainTextures> bakeTerrainTextures(const TerrainBakeInputs& in, int level, int x, int y, const TerrainBakeConfig& cfg = {}, TerrainBakeStats* stats = nullptr);

}
