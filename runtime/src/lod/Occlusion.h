#pragma once
// Runtime TVDT occlusion override: reads Data\lodlite\<world>.tvdt and hooks the two
// BGSTerrainNode::CheckVisibility calls in BGSTerrainNode::Update.
// Skyrim SE 1.5.97-only port of upstream v0.7.0-alpha e1738e5 (upstream table: SE 31048 / AE 31835
// with hints +0x49/+0x5B -> SE 31073 / AE 31865). Occlusion.cpp carries the fail-closed ABI gate.

namespace lodlite::lod {

bool InstallOcclusion();

}
