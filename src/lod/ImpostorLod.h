#pragma once
// Octahedral impostor trees in object LOD: one sheet texture pair per tree model and one quad per
// tree, which our Community Shaders fork turns toward the camera and textures from the sheet
// (Lighting.hlsl IMPOSTOR, LodImpostor.hlsli). The stock shaders see a zero-area quad: the
// tree draws nothing, it does not break.
//
// Vertex payload (all four vertices sit at the tree's centre; the shader expands them):
//   colour r = corner (0..3: (-1,-1) (1,-1) (1,1) (-1,1)) | frames per side << 2
//   colour g = yaw, 256 steps per turn (the model's rotation about Z; tilt is not kept)
//   colour b, a = half side of a frame in world units x 4, 16 bits (b high byte)
//   uv = (sheet index, sheets per atlas row): 0, 1 with one sheet per texture
// The shape keeps the tree cards' name (treepassthru: same engine handling); the shader hook
// recognises it by its texture folder, kImpostorTextures.
#include "Impostors.h"
#include "ObjectChunk.h"
#include "TreeBillboards.h"
#include "vfs/AssetSource.h"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

namespace lodlite::lod {

inline constexpr std::string_view kImpostorTextures = "textures\\lodlite\\impostors\\";

// Sheet texture of a tree model (meshes\\...): kImpostorTextures + the path below meshes\\, folders
// joined with '_' (+ "_n.dds" for the normals).
std::string impostorTexturePath(const std::string& model);

struct ImpostorLodConfig {
	ImpostorBakeConfig bake = [] {
		ImpostorBakeConfig c;
		c.frames = 12;  // pine IoU 0.91 at 12 x 12 x 64 (lodlite_cli impostor)
		c.image.maxSize = 64;
		return c;
	}();
	TreeLodRules rules;
};

// Sheets baked this run, one per model (no disk cache yet: every run bakes the models it uses).
class ImpostorSet {
public:
	// pbr: PGLite's TruePBR rules, applied to each model as the game loads it (null: the file as it is).
	ImpostorSet(const vfs::AssetSource& assets, render::Gpu& gpu, ImpostorLodConfig cfg, const PbrPatcher* pbr = nullptr);
	~ImpostorSet();

	// Highest vertex (model-space Z) without baking; nullopt when the model cannot be read or is
	// empty (removed by a mod). One thread, as get().
	std::optional<float> top(const std::string& model);
	// Bakes on first use. nullptr when the model cannot be read or draws nothing. One thread.
	const ImpostorSheet* get(const std::string& model);
	const ImpostorLodConfig& config() const { return cfg_; }

	// Writes the sheet pair of every model get() baked, below the mod folder 'out'. Returns the count.
	size_t write(const std::filesystem::path& out, render::Gpu* gpu) const;

	struct Stats {
		size_t baked = 0, empty = 0, failed = 0;
		double bakeSeconds = 0;
		std::vector<std::string> failedModels;
	};
	const Stats& stats() const { return stats_; }
	const std::vector<std::string>& missingTextures() const;

private:
	const vfs::AssetSource& assets_;
	const PbrPatcher* pbr_;
	ImpostorLodConfig cfg_;
	std::unique_ptr<render::ViewBaker> baker_;
	struct Entry {
		std::optional<std::vector<nif::Mesh>> meshes;  // until baked; nullopt: unreadable or empty
		std::optional<float> top;
		std::unique_ptr<ImpostorSheet> sheet;
		bool baked = false;  // tried
	};
	Entry& entry(const std::string& path);
	std::unordered_map<std::string, Entry> entries_;
	Stats stats_;
};

struct ImpostorTreeStats {
	size_t trees = 0, models = 0;
	size_t small = 0;    // below TreeLodRules::minHeight
	size_t skipped = 0;  // no sheet
};

// Appends one impostor quad per tree to 'shapes': one shape per model and large-ref state (each
// sheet is its own texture), split at the 16-bit limits. Bakes the sheets it needs.
ImpostorTreeStats appendImpostorTrees(std::vector<nif::LodShape>& shapes, const std::vector<TreeInstance>& trees, ImpostorSet& set,
	const BillboardStyle& style);

}
