#pragma once
// Stitch rules derived from the LOD textures mods ship (BACKLOG 3b), for a build without TexGen's
// rule files: a shipped LOD texture (DynDOLOD Resources and the like) is matched against the full
// textures it was stitched from, as a grid of tiles (one texture each, with TexGen's tint), so
// lodlite can stitch it again from the textures the load order shows now. Candidates are compared
// through their lowest-priority copy, usually the game's own: the one the shipped copy was made from.
#include "Image.h"
#include "TexGenRules.h"
#include "vfs/AssetSource.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lodlite::lod {

// Bump when derive's fit changes: cached fits (TexGenDerivedRules) are made again.
inline constexpr int kTexGenDeriveVersion = 2;  // 2: strip _reallod/reallod suffixes

struct DerivedTexGenRule {
	TexGenRule rule;
	int columns = 1, rows = 1;
	float error = 0;  // mean absolute difference to the shipped copy after tint, 0-255
};

class TexGenDeriver {
public:
	// Indexes the load order's textures by file name (nameCandidates).
	explicit TexGenDeriver(const vfs::AssetSource& assets);

	// Textures whose file name is the LOD texture's without "lod" (rocks01lod -> rocks01; also
	// rocks01a ...: up to 3 more letters or digits), outside LOD, PBR and terrain folders; the
	// exact name first, then the shallowest path.
	std::vector<std::string> nameCandidates(std::string_view dest) const;

	// dest's winning copy decodes (derive has something to match).
	bool shippedReadable(std::string_view dest) { return shipped(dest) != nullptr; }

	// The best grid of 1-4 x 1-4 tiles of these candidates for the shipped copy of dest, with each
	// tile's tint; nullopt when dest or every candidate is unreadable. rule.width / height: the
	// copy's size in kTexGenBaseSize units (at least 1).
	std::optional<DerivedTexGenRule> derive(std::string_view dest, const std::vector<std::string>& candidates);

	// How well this layout (TexGen's rule, say) reproduces the shipped copy of dest, with each
	// tile's tint fitted again (on a copy); nullopt when dest or a source is unreadable.
	std::optional<float> fitError(std::string_view dest, TexGenRule rule);

private:
	struct Shipped {
		render::Image image;  // at comparison size
		float width = 1, height = 1;
		bool alpha = false;
	};
	const Shipped* shipped(std::string_view dest);
	// Reads every copy to keep the last (AssetSource has no cheaper way): a few hundred candidates
	// per run, each once.
	const render::Image* lowestCopy(const std::string& path);
	struct Cell {
		uint32_t x, y, w, h;  // on the comparison image
		const render::Image* source;
		TexGenTile* tile;     // its tint is fitted
	};
	// Tints fitted for each cell over the pixels it shows (later cells cover earlier ones); the
	// mean error over the image, uncovered pixels against the stitcher's grey.
	static float fitCells(const render::Image& target, const std::vector<Cell>& cells);

	const vfs::AssetSource& assets_;
	std::map<std::string, std::vector<std::string>, std::less<>> byStem_;
	std::map<std::string, std::optional<render::Image>, std::less<>> images_;  // nullopt: unreadable
	std::map<std::string, std::optional<Shipped>, std::less<>> shipped_;
};

}
