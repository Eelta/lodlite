#pragma once
// Tree billboards in object LOD: per tree, one vertical quad per baked side view (planes
// through the trunk; by default front + side, crossed) and a horizontal quad for a top view
// when one was baked, textured from the atlas.
#include "ObjectChunk.h"
#include "TreeAtlas.h"

namespace lodlite::lod {

struct BillboardStyle {
	std::string diffuse, normal;      // atlas paths as the game loads them (textures\\...)
	uint32_t flags1 = 0x80000000;     // ZBuffer_Test
	uint32_t flags2 = 0x06000031;     // as the engine-format tree billboards: ZBuffer_Write, Double_Sided, Vertex_Colors, ...
	// Vertex colour (grey) per tree: brightness +- variance, picked from the tree's position.
	// DynDOLOD: FlatLODWithNormalMapVertexColor 0.50, FlatLODColorVariance (0.45..0.55 in its
	// output). The engine lights the cards as if they faced up, so a lit bake needs it.
	float brightness = 0.5f, brightnessVariance = 0.05f;
	// Lighting effects 1 / 2 for Soft_Lighting / Rim_Lighting (flags2); the mask (slot 2) is the
	// atlas. Values from DynDOLOD's tree cards (before: nifly's defaults 0.3 / 2 and no mask).
	float softLighting = 2.0f, rimPower = 1.0f;
};

// Which tree references get LOD at all.
struct TreeLodRules {
	float minHeight = 300;  // model height above its origin x ref scale, in units; ferns, grass and shrubs stay out
};

bool wantsBillboard(const TreeImpostor& tree, float scale, const TreeLodRules& rules);

// Impostors the given trees need in the atlas (each once, in first-use order).
std::vector<const TreeImpostor*> billboardSet(const std::vector<TreeInstance>& trees, TreeImpostorCache& cache, const TreeLodRules& rules);

struct BillboardStats {
	size_t trees = 0, quads = 0;
	size_t small = 0;    // below TreeLodRules::minHeight
	size_t skipped = 0;  // no impostor (model unreadable) or not in the atlas
};

// Appends billboards for 'trees' to 'shapes' (one shape per large-ref state, split at the
// 16-bit vertex limit).
// Uses impostors already in the cache (billboardSet put them there); thread-safe.
BillboardStats appendBillboards(std::vector<nif::LodShape>& shapes, const std::vector<TreeInstance>& trees, const TreeImpostorCache& cache,
	const TreeAtlas& atlas, const BillboardStyle& style, const TreeLodRules& rules);

}
