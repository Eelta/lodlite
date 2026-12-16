#pragma once
// Large reference LOD hiding.
//
// Within uLargeRefLODGridSize the engine loads the full models of large references early and hides a
// cell's large-ref LOD segment once every ref in the cell's filtered RNAM list has attached. When the cell
// enters the large-ref grid it starts a countdown with one pending ref per list entry it cannot attach yet.
// The merged RNAM lists hold 0 entries (references that resolved to no form), and the filtered list keeps
// some of them; a 0 never loads, so the count never ends and the LOD keeps drawing over the full models
// (patchy faces where the two surfaces cross).
//
// Once a cell's hide time has passed, the engine only applies it when the LOD node's level or fade state
// changes next; far cells that finish loading while the player stands still keep their LOD drawn.
//
// The fix: drop the 0 entries from the cell's filtered list just before its countdown starts, and run the
// node's segment update once after a cell's hide time passes (from the terrain manager's per-frame update).
// The engine's own counting, fade and hiding rules stay unchanged.
//
// A listener (lod/MidRing) can take a cell over instead: the engine then loads none of its refs as large
// (the cell's list is emptied before the countdown starts), its -LargeRef LOD stays drawn until the
// listener hides it (HideCellLargeRefLod), and the listener hears when the cell leaves the grid.

namespace lodlite::engine {

class LargeRefListener
{
public:
	virtual ~LargeRefListener() = default;
	// A cell enters the world's large-ref grid; its countdown does not exist yet. True: the listener
	// takes the cell (no engine large refs there, its LOD waits for HideCellLargeRefLod).
	virtual bool CellEntering(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y) = 0;
	// A cell left the grid (its countdown is gone, the engine draws its LOD again).
	virtual void CellLeft(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y) = 0;
};

// a_listener: may be null (fix only); must outlive the game.
void InstallLargeRefLodFix(LargeRefListener* a_listener);

// A taken cell's -LargeRef LOD: hidden from now on (applied with the next segment refresh; drawn again
// when the cell leaves the grid). False when the cell has no countdown (not in the large-ref grid).
bool HideCellLargeRefLod(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y);

}
