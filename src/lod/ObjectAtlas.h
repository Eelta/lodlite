#pragma once
// Object LOD atlas. Most LOD shapes map their texture once (UVs inside one repeat); those share
// a few pages per world, so a chunk draws one shape per page and kind (obj, objpassthru, snow,
// large ref) instead of one per texture. Tiling shapes (walls, roads: UVs over several repeats)
// keep their own texture.
//
// Slots are stable: a texture set keeps its square, power-of-two slot while any chunk uses it,
// and slots are never repacked. A mod that adds textures adds slots and rewrites only the pages
// that get them; chunks that do not use them are not rebuilt. A slot whose source changes size
// moves (new id), which rebuilds the chunks that use it. Chunks keep the ids of the slots they
// use (WorldLod manifest); ids are never reused within one generation of the state file.
//
// A slot holds the texture resized to (side - 2 x gutter) square; the gutter repeats the
// texture's opposite edges, so filtering at the UV seams matches a repeating texture, and
// mips keep slots apart down to side / gutter (slots are aligned to their size). SSE stores LOD
// UVs as half floats: about one texel of a 4096 page near u = 1, well inside the gutter.
//
// State: <out>\lodlite\<world>.atlas. Pages: textures\lodlite\atlas\<world>.<n>.dds and
// <n>_n.dds, BC7; pages of alpha-tested textures keep their coverage in the mips, the others
// are opaque.
#include "Nif.h"
#include "vfs/AssetSource.h"

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lodlite::render {
class Gpu;
struct Image;
}

namespace lodlite::lod {

struct ObjectAtlasConfig {
	bool enabled = true;
	uint32_t page = 4096;
	uint32_t maxLodTile = 512;   // textures made for LOD (textures\lod\, "lod" in the name, stitched TexGen copies)
	uint32_t maxFullTile = 256;  // full-model textures dressed onto LOD shapes, PBR copies
	uint32_t minTile = 32;
	auto operator<=>(const ObjectAtlasConfig&) const = default;
};

// A shape's texture set as the atlas keys it.
struct AtlasKey {
	std::string diffuse, normal;  // lower-case textures\ paths; normal empty: flat
	bool alpha = false;           // alpha-tested (objpassthru)
	auto operator<=>(const AtlasKey&) const = default;
};
AtlasKey atlasKey(const nif::Material& m, bool alphaTested);

// UVs (material scale and offset applied) count as inside one repeat within this slack.
inline constexpr float kAtlasUvSlack = 0.01f;
// The whole-repeat shift that puts a part's UVs in [0, 1] (to subtract), or nullopt when they span
// more than one repeat, or the part has no UVs or no diffuse texture.
std::optional<std::array<float, 2>> atlasUvShift(const nif::Mesh& m);

struct AtlasSlot {
	uint32_t id = 0;
	uint32_t page = 0, x = 0, y = 0, side = 0;  // pixels from the page's top left
	uint32_t width = 0, height = 0;             // source size when placed
	uint64_t stamp = 0;                         // source stamps (diffuse and normal) when last painted
	AtlasKey key;
};

struct ObjectAtlasStats {
	size_t slots = 0, pages = 0;                              // after update
	size_t added = 0, moved = 0, freed = 0, repainted = 0;    // in this update
	size_t unavailable = 0;                                   // keys whose diffuse texture cannot be read: own texture
	size_t pagesWritten = 0, pagesRemoved = 0, failedSources = 0;
	uint64_t usedPixels = 0;  // area of the slots
	std::vector<std::string> unavailablePaths;
};

class ObjectAtlas {
public:
	// Loads the state of an earlier build. None, or one made with other settings: empty, with a
	// new generation and the old pages deleted.
	ObjectAtlas(std::filesystem::path out, std::string world, const ObjectAtlasConfig& cfg, const vfs::AssetSource& assets);

	// Chunk manifests store it: their slot ids mean nothing in another generation.
	uint64_t generation() const { return generation_; }
	bool live(uint32_t id) const { return slots_.contains(id); }
	const AtlasKey* keyOf(uint32_t id) const;

	// Keeps a slot for each key in 'used' and frees the others. A new key gets a slot when its
	// diffuse texture can be read; a key whose source changed size moves, one whose source changed
	// otherwise is repainted. Returns the ids that are gone (freed or moved). Not thread-safe;
	// find() and map() are, once it has run.
	std::set<uint32_t> update(const std::set<AtlasKey>& used);

	const AtlasSlot* find(const AtlasKey& key) const;
	// A UV of the source (clamped to [0, 1]) in its slot's page.
	std::array<float, 2> map(const AtlasSlot& s, std::array<float, 2> uv) const;
	std::string diffusePath(uint32_t page) const;  // Data paths
	std::string normalPath(uint32_t page) const;

	// Paints the pages whose slots were added or repainted, or whose files are missing; deletes
	// pages left empty; saves the state.
	void write(render::Gpu* gpu, unsigned threads);

	const ObjectAtlasStats& stats() const { return stats_; }

	// Every page the state lists is on disk (true when there is no state: nothing written yet).
	static bool present(const std::filesystem::path& out, std::string_view world);

private:
	struct Page {
		bool alpha = false;
		bool dirty = false;
		std::vector<uint32_t> slots;  // ids
	};
	uint32_t gutter(uint32_t side) const { return std::max(4u, side / 32); }
	uint32_t wantedSide(const AtlasKey& k, uint32_t width, uint32_t height) const;
	std::optional<std::vector<uint8_t>> read(const std::string& dataPath) const;
	uint64_t stamp(const AtlasKey& k) const;
	std::optional<std::array<uint32_t, 2>> sourceSize(const AtlasKey& k) const;
	void place(AtlasSlot& s);
	std::optional<std::array<uint32_t, 2>> freeBlock(const Page& page, uint32_t x, uint32_t y, uint32_t size, uint32_t side) const;
	void release(uint32_t id);
	bool paint(const AtlasSlot& s, render::Image& color, render::Image& normal) const;
	void save() const;

	std::filesystem::path out_;
	std::string world_;
	ObjectAtlasConfig cfg_;
	const vfs::AssetSource& assets_;
	uint64_t generation_ = 0;
	uint32_t next_ = 1;
	std::map<uint32_t, AtlasSlot> slots_;  // by id
	std::map<AtlasKey, uint32_t> byKey_;
	std::vector<Page> pages_;
	ObjectAtlasStats stats_;
};

// <out>\lodlite\<world>.atlas
std::string objectAtlasStatePath(std::string_view world);

}
