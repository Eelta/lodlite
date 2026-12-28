#pragma once
// Runtime TVDT occlusion override: reads Data\lodlite\<world>.tvdt and hooks the two
// BGSTerrainNode::CheckVisibility calls in BGSTerrainNode::Update (ID 31835).
// Also exposes conservative per-cell visibility queries for MidRing and DynamicLod.

#include <cstdint>

namespace lodlite::lod {

bool InstallOcclusion(bool a_cullClones = true);

// True when TVDT clone culling is currently active (installed, bCullClones enabled,
// engine bEnableOcclusion != 0, camera not above MHDT max height, and not in tfc freecam).
bool OcclusionCullingActive() noexcept;

// Active camera cell coordinates (matches BGSTerrainNode's eye cell), falling back to player pos.
bool CurrentEyeCell(std::int32_t& a_outX, std::int32_t& a_outY) noexcept;

// Conservative TVDT visibility check for a MidRing / DynamicLod cell viewed from (a_eyeX, a_eyeY).
// Fails open (returns true) when occlusion is inactive/bypassed, no .tvdt is loaded for the world,
// the world's quadtree is not yet verified, or the target is within 2 cells of the eye.
// When a_exact is false (preload gate), checks the 3x3 cell neighborhood around the eye.
// Guards LOD4 (4x4 cell) block boundaries by also checking adjacent LOD4 block(s) when the
// target sits on a block edge so large meshes overhanging a boundary are never falsely culled.
bool IsCellVisible(RE::TESWorldSpace* a_world, std::int32_t a_eyeX, std::int32_t a_eyeY,
	std::int32_t a_targetX, std::int32_t a_targetY, bool a_exact) noexcept;

}
