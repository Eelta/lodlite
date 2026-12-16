#pragma once
// Stand-ins in game. lodlite_cli keeps child-world LOD (WhiterunWorld, Dragonsreach seen from
// Tamriel) visible in loaded parent cells with one static model per cell (src/lod/StandIns).
// No plugin and no refs: when an exterior cell has loaded, its model is attached to the cell's
// 3D at the cell centre, and goes away with it. The cells that have one are listed in
// Data\lodlite\<world>.standins; the models are meshes\lodlite\standins\<world>\<x>.<y>.nif.

namespace lodlite::lod
{
	// At kDataLoaded (the event sources exist from there).
	void InstallStandIns();
}
