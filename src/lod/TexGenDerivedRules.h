#pragma once
// Rules for the LOD textures mods ship that no TexGen rule covers (with no DynDOLOD program folder:
// the stitched textures DynDOLOD Resources ships), fitted from the shipped copies (TexGenDeriver)
// with the file-name candidates, so a build stitches them again from the textures the load order
// shows now. Only fits under an error limit are used; the others keep the shipped copy. Fits are
// cached by the shipped copy's and the candidates' stamps.
#include "TexGenRules.h"

#include <filesystem>

namespace lodlite::lod {

struct TexGenDeriveConfig {
	float maxError = 3.0f;  // mean absolute difference to the shipped copy, 0-255
};

struct TexGenDeriveStats {
	size_t lodTextures = 0;     // shipped LOD textures with no rule
	size_t withCandidates = 0;  // of those, with file-name candidates
	size_t fitted = 0, cached = 0;  // fits made this run / read from the cache
	size_t accepted = 0;        // under the error limit: added
	double seconds = 0;
};

// Adds the accepted rules to 'rules' (only LOD textures it has no rule for). Fits are cached in
// <out>\lodlite\texgen.derived (out empty: no cache, every run fits).
TexGenDeriveStats deriveMissingTexGenRules(TexGenRules& rules, const vfs::AssetSource& assets, const std::filesystem::path& out,
	const TexGenDeriveConfig& cfg = {});

}
