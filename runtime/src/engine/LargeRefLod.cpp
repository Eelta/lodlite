#include "engine/LargeRefLod.h"

#include "engine/CallHook.h"
#include "engine/TerrainLod.h"
#include "util/Profile.h"

namespace lodlite::engine {

namespace {

	// Skyrim SE 1.5.97: BGSLargeRefData lives at TESWorldSpace + 0x250 — verified in SE 13278
	// (+0x38A `add rcx,0x250` before calling SE 17819 with the large-ref data pointer) and via
	// CommonLib's shared TESWorldSpace layout (`largeRefData // 250`).
	//   +0x60  BSTHashMap<CellID, FormID*> filtered lists   (StandardParent scatter table)
	//   +0x90  BSSpinLock                                    (SE 17815..17822 lock +0x90)
	//   +0xC8  BSTHashMap<CellID, CellCountdown> countdowns  (SE 17821/17822/17832 use +0xD0 as
	//          map+8; capacity +0xC, sentinel +0x18, entries +0x28 are at data +0xD4/+0xE0/+0xF0;
	//          entry 24 bytes: key +0x00, value +0x04 (8 bytes), chain +0x10)
	// AE 1.6.1170 used the same offsets (the +0xD0 pointer in SE is simply map+8).
	constexpr std::ptrdiff_t kFilteredOffset = 0x60;
	constexpr std::ptrdiff_t kLockOffset = 0x90;
	constexpr std::ptrdiff_t kCountdownOffset = 0xC8;
	constexpr std::ptrdiff_t kLargeRefDataOffset = 0x250;

	struct CellCountdown
	{
		std::uint32_t hideAtMs;  // engine tick (ms) after which the cell's large-ref LOD may hide; ~0 while counting
		std::uint32_t pending;   // refs still to attach; ~0 once hideAtMs is set
	};
	static_assert(sizeof(CellCountdown) == 8);
	constexpr std::uint32_t kUnset = 0xFFFFFFFF;

	using CellLists = RE::BSTHashMap<std::uint32_t, RE::FormID*>;
	using Countdowns = RE::BSTHashMap<std::uint32_t, CellCountdown>;

	std::byte* LargeRefData(RE::TESWorldSpace* a_world)
	{
		return reinterpret_cast<std::byte*>(a_world) + kLargeRefDataOffset;
	}

	LargeRefListener* s_listener = nullptr;
	bool s_active = false;

	RE::TESWorldSpace* WorldOf(RE::BGSLargeRefData* a_data)
	{
		return reinterpret_cast<RE::TESWorldSpace*>(reinterpret_cast<std::byte*>(a_data) - kLargeRefDataOffset);
	}

	// Removes the 0 entries (RNAM refs that resolved to no form) from a cell's list, in place.
	std::uint32_t DropEmptyEntries(RE::FormID* a_list)
	{
		const std::uint32_t count = a_list[0];
		std::uint32_t kept = 0;
		for (std::uint32_t i = 0; i < count; ++i)
			if (a_list[1 + i] != 0)
				a_list[1 + kept++] = a_list[1 + i];
		a_list[0] = kept;
		return count - kept;
	}

	// SE 17817 loops over the whole N x N large-ref grid around the centre object and calls
	// SE 17821 for every cell each round — including cells 17821 rejects with its early returns
	// (already counted down, or no filtered large-ref list). SeCellEnterWouldProcess repeats
	// those early-outs so the listener and the filtered-list edits only run for cells the
	// engine is actually about to enter; every other call just forwards to the original.
	// Constants are the SE 1.5.97 ones read by 17817/17821 themselves:
	//   RVA 0x2F26B20  centre object pointer  (`mov rax,[rip+0x2CEBFFC]` at 17817+0x1D)
	//   RVA 0x1DB5598  grid size (half = >>1) (`mov edi,[rip+0x1B7AA8A]` at 17817+0x8, `mov r9d,...` at 17821+0x59)
	//   SE 13169 = `mov rax,[rcx+0x140]; ret` gives the centre's world; 17821 returns when
	//   `[world+0xA0] & 0x40` or when the grid bounds / countdown-exists / no-filtered-list tests fail.
	constexpr std::uint64_t kCentrePtrRva = 0x2F26B20;
	constexpr std::uint64_t kGridSizeRva = 0x1DB5598;

	bool CellEnterWouldProcess(RE::BGSLargeRefData* a_data, std::int32_t a_x, std::int32_t a_y)
	{
		auto* worldBytes = reinterpret_cast<std::byte*>(WorldOf(a_data));
		const auto* module = reinterpret_cast<const std::byte*>(REL::Module::get().base());
		const auto* centre = *reinterpret_cast<const std::byte* const*>(module + kCentrePtrRva);
		if (!centre || *reinterpret_cast<const std::byte* const*>(centre + 0x140) != worldBytes)
			return false;  // not the world the engine is updating its large-ref grid for
		if (*reinterpret_cast<const std::uint8_t*>(worldBytes + 0xA0) & 0x40)
			return false;  // 17821+0xAC: world flag tested after the centre's world is resolved
		const std::int32_t limit = *reinterpret_cast<const std::int32_t*>(module + kGridSizeRva) >> 1;
		const std::int32_t dx = a_x - *reinterpret_cast<const std::int32_t*>(centre + 0xB0);
		const std::int32_t dy = a_y - *reinterpret_cast<const std::int32_t*>(centre + 0xB4);
		if ((dx < 0 ? -dx : dx) > limit || (dy < 0 ? -dy : dy) > limit)
			return false;  // 17821+0x89/+0x92: outside the large-ref grid
		auto* base = reinterpret_cast<std::byte*>(a_data);
		RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(base + kLockOffset));
		const auto& countdowns = *reinterpret_cast<const Countdowns*>(base + kCountdownOffset);
		if (countdowns.find(CellKey(a_x, a_y)) != countdowns.end())
			return false;  // 17821+0x126/+0x171: countdown already exists -> unlock and return
		const auto& lists = *reinterpret_cast<const CellLists*>(base + kFilteredOffset);
		const auto it = lists.find(CellKey(a_x, a_y));
		if (it == lists.end() || !it->second)
			return false;  // 17821+0x164/...: no filtered large-ref list for this cell -> return
		return true;
	}

	// SE 17821 (RVA 0x23B0D0, AE 18236): the cell-entered-grid handler. SE 17817+0x99 is the one
	// call site that reaches it in 1.5.97 (AE had two callers, 18232+0x99 and 18234+0xE9; the
	// second does not exist in 1.5.97 — SE 17817 is the whole enter loop, called from SE 17819).
	struct CellEnteredGrid
	{
		static void thunk(RE::BGSLargeRefData* a_data, std::int32_t a_x, std::int32_t a_y)
		{
			// 17817 calls 17821 for every cell of the grid each round; cells 17821 would reject
			// must not reach the listener or have their filtered list edited.
			if (!s_active || !CellEnterWouldProcess(a_data, a_x, a_y)) {
				func(a_data, a_x, a_y);
				return;
			}
			const bool taken = s_listener && s_listener->CellEntering(WorldOf(a_data), a_x, a_y);
			std::uint32_t dropped = 0;
			auto* base = reinterpret_cast<std::byte*>(a_data);
			{
				RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(base + kLockOffset));
				auto& lists = *reinterpret_cast<CellLists*>(base + kFilteredOffset);
				if (auto it = lists.find(CellKey(a_x, a_y)); it != lists.end() && it->second) {
					if (taken)
						it->second[0] = 0;  // the engine queues and marks nothing in this cell
					else
						dropped = DropEmptyEntries(it->second);
				}
			}
			if (dropped)
				logger::info("cell {},{}: {} empty large ref entries dropped", a_x, a_y, dropped);
			func(a_data, a_x, a_y);
			if (taken) {
				// With nothing pending the engine set the hide time to now + fade: wait for the listener.
				RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(base + kLockOffset));
				auto& countdowns = *reinterpret_cast<Countdowns*>(base + kCountdownOffset);
				if (auto it = countdowns.find(CellKey(a_x, a_y)); it != countdowns.end())
					it->second = { kUnset, 1 };
			}
		}

		static inline REL::Relocation<decltype(thunk)> func;
	};

	// SE 17822 (RVA 0x23B560, AE 18237): removes a cell from the large-ref grid. It takes the
	// cell coordinates as 32-bit values (both SE callers `movsx edx, ax` / `movsx r8d, cx`) and its
	// return value is ignored by both callers.
	// Callers (SE): 17818+0x151 (clear-all: copies the countdown map and removes every entry; AE
	// 18233) and 17820+0x1D7 (grid-leave: walks countdown entries outside the grid and removes
	// them, all with dl=1 or one per call with dl=0; AE 18235).
	// SE 17822 itself early-returns without touching the countdown map when the centre's world is
	// null or has `[world+0xA0]&0x40` (the same checks as 17821). Notify the listener only when a
	// countdown entry existed before the call and is gone afterwards; otherwise the engine still
	// holds the cell and MidRing must keep its models.
	struct CellLeftGrid
	{
		static std::int64_t thunk(RE::BGSLargeRefData* a_data, std::int32_t a_x, std::int32_t a_y)
		{
			auto* base = reinterpret_cast<std::byte*>(a_data);
			const auto key = CellKey(a_x, a_y);
			bool had = false;
			{
				RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(base + kLockOffset));
				const auto& countdowns = *reinterpret_cast<const Countdowns*>(base + kCountdownOffset);
				had = countdowns.find(key) != countdowns.end();
			}
			const auto r = func(a_data, a_x, a_y);
			if (had && s_listener) {
				bool still = false;
				{
					RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(base + kLockOffset));
					const auto& countdowns = *reinterpret_cast<const Countdowns*>(base + kCountdownOffset);
					still = countdowns.find(key) != countdowns.end();
				}
				if (!still)
					s_listener->CellLeft(WorldOf(a_data), a_x, a_y);
			}
			return r;
		}

		static inline REL::Relocation<decltype(thunk)> func;
	};

	// The engine ticks each terrain manager's quadtree; RefreshExpired is run from that tick.
	constexpr std::uint32_t kCheckMs = 250;

	// Per terrain manager (each has its own quadtree): main thread only (terrain tick).
	struct HandledCell
	{
		std::uint32_t hideAtMs = 0;
		const std::byte* block = nullptr;  // loaded objectBlock updated; reloads get a new block
	};
	struct RefreshState
	{
		std::uint32_t lastCheckMs = 0;
		RE::TESWorldSpace* world = nullptr;
		std::unordered_map<std::uint32_t, HandledCell> refreshed;  // cell key -> hide time + block handled
	};
	std::unordered_map<std::byte*, RefreshState> s_refresh;

	void RefreshExpired(std::byte* a_manager)
	{
		auto& st = s_refresh[a_manager];
		const std::uint32_t now = TickMs();
		if (now - st.lastCheckMs < kCheckMs)
			return;
		st.lastCheckMs = now;
		prof::Scope profScope(prof::Bucket::kRefresh, 0);
		auto* world = TerrainWorld(a_manager);
		if (!world)
			return;
		if (world != st.world) {  // cell keys of the last world mean nothing here
			st.refreshed.clear();
			st.world = world;
		}
		auto& refreshed = st.refreshed;

		std::vector<std::uint32_t> due, dueHideAt;  // cell keys, and their hide times
		{
			auto* data = LargeRefData(world);
			RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(data + kLockOffset));
			auto& countdowns = *reinterpret_cast<Countdowns*>(data + kCountdownOffset);
			std::erase_if(refreshed, [&](const auto& e) {
				auto it = countdowns.find(e.first);
				return it == countdowns.end() || it->second.hideAtMs != e.second.hideAtMs;
			});
			for (auto& [key, c] : countdowns) {
				if (c.hideAtMs == kUnset || static_cast<std::int32_t>(now - c.hideAtMs) <= 0)
					continue;
				if (const auto it = refreshed.find(key); it != refreshed.end()) {
					// If the node's object LOD block was unloaded and reloaded (occlusion or
					// teleport/world change) while countdowns kept the same hideAtMs, re-run
					// UpdateSegments so the reloaded block hides its -LargeRef segments too.
					if (LoadedObjectBlock(a_manager, key) == it->second.block)
						continue;
					refreshed.erase(it);
				}
				due.push_back(key);
				dueHideAt.push_back(c.hideAtMs);
			}
		}
		// Only cells whose node was updated count as handled; the others (block still loading, or no
		// level-4 node there) are tried again next check, a quadtree walk each.
		const auto reached = RefreshCellSegments(a_manager, due);
		profScope.SetCount(static_cast<std::uint32_t>(due.size()));
		for (std::size_t i = 0; i < due.size(); ++i)
			if (reached[i])
				refreshed.emplace(due[i], HandledCell{ dueHideAt[i], reached[i] });
	}

}

void InstallLargeRefLodFix(LargeRefListener* a_listener)
{
	// SE 1.5.97 hook sites, all verified at load (RVA + call rel32 + callee prologue):
	//   cell enters large-ref grid : SE 17817 (enter loop) +0x99 -> SE 17821 (handler)
	//   cell leaves large-ref grid : SE 17818 +0x151 -> SE 17822, SE 17820 +0x1D7 -> SE 17822
	//   terrain round-robin tick   : installed by InstallTerrainTick (SE 31017+0x26D -> 31041)
	constexpr HookSpec kEnterSpec{
		.callerRva = 0x23AB00,
		.targetRva = 0x23B0D0,
		.siteRva = 0x23AB99,
		.targetBytes = "\x48\x89\x4C\x24\x08\x55\x53\x56\x57\x41\x54\x41"sv,
	};
	if (!HookCall<CellEnteredGrid>(REL::ID(17817), 0x99, REL::ID(17821), "large ref LOD fix", kEnterSpec) || !InstallTerrainTick())
		return;
	s_active = true;
	AddTerrainTick(RefreshExpired);
	logger::info("large ref LOD fix installed");
	if (!a_listener)
		return;
	constexpr HookSpec kLeftSpecA{
		.callerRva = 0x23ABE0,
		.targetRva = 0x23B560,
		.siteRva = 0x23AD31,
		.targetBytes = "\x48\x8B\xC4\x55\x41\x54\x41\x55\x41\x56\x41\x57"sv,
	};
	constexpr HookSpec kLeftSpecB{
		.callerRva = 0x23AE70,
		.targetRva = 0x23B560,
		.siteRva = 0x23B047,
		.targetBytes = "\x48\x8B\xC4\x55\x41\x54\x41\x55\x41\x56\x41\x57"sv,
	};
	if (!HookCall<CellLeftGrid>(REL::ID(17818), 0x151, REL::ID(17822), "large ref grid", kLeftSpecA) ||
		!HookCall<CellLeftGrid>(REL::ID(17820), 0x1D7, REL::ID(17822), "large ref grid", kLeftSpecB)) {
		logger::error("large ref grid: cell-left hook(s) not installed, no listener");
		return;
	}
	s_listener = a_listener;
}

bool HideCellLargeRefLod(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y)
{
	auto* data = LargeRefData(a_world);
	RE::BSSpinLockGuard guard(*reinterpret_cast<RE::BSSpinLock*>(data + kLockOffset));
	auto& countdowns = *reinterpret_cast<Countdowns*>(data + kCountdownOffset);
	const auto it = countdowns.find(CellKey(a_x, a_y));
	if (it == countdowns.end())
		return false;
	// A hide time already past: RefreshExpired runs the node's segment update.
	std::uint32_t past = TickMs() - 1;
	if (past == kUnset)
		past = kUnset - 1;
	it->second = { past, kUnset };
	return true;
}

}
