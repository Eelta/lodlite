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
	// Single-sided back-to-back quads (no Double_Sided: Skyrim's LOD shader never flips TBN on
	// backfaces), with Soft_Lighting for smooth foliage terminator wrap and no Rim_Lighting halo.
	uint32_t flags2 = 0x02000021;     // ZBuffer_Write | Vertex_Colors | Soft_Lighting
	// Vertex colour (grey) per tree: brightness +- variance, hashed from the tree's position,
	// with subtle ground-contact AO on the bottom two vertices (bottomShade) so trees sit
	// naturally on the terrain without tripping CS Skylighting's dark-vertexAO cave penalty.
	float brightness = 0.85f, brightnessVariance = 0.07f, bottomShade = 0.85f;
	// Lighting effects 1 / 2 for Soft_Lighting (slot 2 = tree atlas).
	float softLighting = 0.8f, rimPower = 0.0f;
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
