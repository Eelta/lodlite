#pragma once
// TexGen's LOD texture rules, read as input. LOD models (DynDOLOD Resources, mesh mods) point at
// stitched LOD textures (textures\lod\...) that TexGen builds from full textures; these rules say
// which full textures, where on the LOD texture and how tinted. Reading them lets lodlite build
// those textures itself from the textures the load order shows now (texture replacers, PBR packs)
// instead of shipping stale copies. Format: dyndolod.info/Mod-Authors, "How to add stitched LOD
// textures creation rules to TexGen".
//
// Rule files are DynDOLOD_SSE_TexGen_[noalpha|alpha|copy]_<plugin key>.txt, where the plugin key
// is a plugin file name without its non-alphanumeric characters ("skyrimesm"); a file counts only
// while that plugin is active. DynDOLOD ships them in Edit Scripts\DynDOLOD\Configs, mods in
// Data\DynDOLOD\ (same file name: the mod's copy wins).
#include "vfs/AssetSource.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lodlite::vfs {
class Mo2Instance;
}

namespace lodlite::lod {

// One full texture placed on a LOD texture. Sizes and positions are in units of the base tile
// size; the LOD texture is width x height units.
struct TexGenTile {
	std::string source;  // normalized Data path; "dyndolod-temp\..." is another rule's output
	int brightness = 0;  // added to each 8-bit channel
	std::array<float, 3> gamma{1, 1, 1};  // per channel: c = c^(1/gamma)
	float w = 1, h = 1, x = 0, y = 0;
	bool operator==(const TexGenTile&) const = default;
};

// TexGen's tint of one 8-bit colour channel: 255 (v/255)^(1/gamma) + brightness, rounded and
// clamped (gamma <= 0 or 1: none).
uint8_t texGenTint(double v, float gamma, int brightness);

struct TexGenRule {
	std::string dest;  // normalized Data path
	std::vector<TexGenTile> tiles;
	float width = 1, height = 1;
	bool alpha = false;  // keep the sources' alpha (cut-outs); else opaque
	bool operator==(const TexGenRule&) const = default;
};

// A rule file load() read: its lower-case name and where it came from (a Configs folder, or the
// mod or archive that ships it in Data\DynDOLOD\).
struct TexGenRuleFile {
	std::string name;
	std::string origin;
};

class TexGenRules {
public:
	// configDirs: DynDOLOD's Configs folders; Data\DynDOLOD\ files from 'assets' supersede them.
	// activePlugins: file names in load order (rules apply in that order: a later file
	// redefining a LOD texture replaces it).
	static TexGenRules load(const std::vector<std::filesystem::path>& configDirs, const vfs::AssetSource& assets,
		const std::vector<std::string>& activePlugins, std::vector<std::string>* notes = nullptr);

	const TexGenRule* find(std::string_view dest) const;
	// Every rule by its LOD texture (normalized Data path).
	const std::map<std::string, TexGenRule, std::less<>>& all() const { return rules_; }
	// The files the rules came from (active plugins only), in the order they were applied.
	const std::vector<TexGenRuleFile>& sources() const { return sources_; }
	// _copy_ rules: a normal map TexGen creates from another one ("x_n.dds" missing); empty if none.
	std::string normalAlias(std::string_view path) const;
	// Adds rules for LOD textures that have none (TexGenDerivedRules); the fingerprint follows them.
	void addMissing(std::vector<TexGenRule> rules);

	size_t size() const { return rules_.size(); }
	size_t files() const { return sources_.size(); }
	// Changes whenever any rule does: chunk inputs depend on which LOD textures have rules.
	uint64_t fingerprint() const { return fingerprint_; }

private:
	std::map<std::string, TexGenRule, std::less<>> rules_;
	std::map<std::string, std::string, std::less<>> copies_;
	std::vector<TexGenRuleFile> sources_;
	uint64_t fingerprint_ = 0;
};

// One stitched-texture line of a rule file (tabs: brightness, gamma R G B, source, w, h, x, y, LOD
// texture, its width, height): the tile, and the LOD texture's path and size in shape.dest /
// width / height; false when it is not one.
bool parseTexGenRuleLine(std::string_view line, TexGenTile& tile, TexGenRule& shape);
// The line parseTexGenRuleLine reads back (rule: the LOD texture's path and size).
std::string formatTexGenRuleLine(const TexGenTile& tile, const TexGenRule& rule);

// "Skyrim.esm" -> "skyrimesm": the plugin key in rule file names.
std::string texGenPluginKey(std::string_view pluginFile);


// Edit Scripts\DynDOLOD\Configs next to each TexGen or DynDOLOD program registered in MO2.
std::vector<std::filesystem::path> texGenRuleFolders(const vfs::Mo2Instance& mo2);

}
