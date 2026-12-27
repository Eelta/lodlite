#include "engine/TerrainLod.h"

#include "engine/CallHook.h"
#include "RE/M/Misc.h"

namespace lodlite::engine {

namespace {

	// Object LOD quadtree node, 80 bytes, four children in one block. Verified against Skyrim
	// SE 1.5.97: SE 31063 recurses over `children = [node+0x30]` with `index * 0x50` and reads
	// the level as `[node+0x40] >> 21 & 0x3FC`; SE 31062 reads cell X/Y at +0x48/+0x4A; SE 31060
	// uses the block at +0x10 and its state at block+0xC.
	struct LodNode
	{
		static std::uint32_t Level(const std::byte* a_node) { return (*reinterpret_cast<const std::uint32_t*>(a_node + 0x40) >> 21) & 0x3FC; }
		static std::int32_t X(const std::byte* a_node) { return *reinterpret_cast<const std::int16_t*>(a_node + 0x48); }
		static std::int32_t Y(const std::byte* a_node) { return *reinterpret_cast<const std::int16_t*>(a_node + 0x4A); }
		static std::byte* Children(const std::byte* a_node) { return *reinterpret_cast<std::byte* const*>(a_node + 0x30); }
		// SE 31060 (the segment update): the node's object LOD block (+0x10) is there and its
		// state (+0xC, bits 28-30) is 3 or 4; otherwise the update returns without doing anything.
		static const std::byte* LoadedBlock(const std::byte* a_node)
		{
			const auto* block = *reinterpret_cast<const std::byte* const*>(a_node + 0x10);
			if (!block)
				return nullptr;
			const auto state = *reinterpret_cast<const std::uint32_t*>(block + 0xC) & 0x70000000;
			return (state == 0x30000000 || state == 0x40000000) ? block : nullptr;
		}
		static constexpr std::ptrdiff_t kSize = 80;

		// The level-4 node (16 cells, one segment each) holding the cell, or null.
		static std::byte* Find(std::byte* a_root, std::int32_t a_x, std::int32_t a_y)
		{
			std::byte* node = a_root;
			while (node && Level(node) > 4) {
				std::byte* children = Children(node);
				std::byte* next = nullptr;
				for (int i = 0; children && i < 4 && !next; ++i) {
					std::byte* c = children + i * kSize;
					const auto size = static_cast<std::int32_t>(Level(c));
					if (a_x >= X(c) && a_x < X(c) + size && a_y >= Y(c) && a_y < Y(c) + size)
						next = c;
				}
				node = next;
			}
			return node && Level(node) == 4 ? node : nullptr;
		}
	};

	std::vector<TerrainTick> s_ticks;  // added at load
	bool s_installed = false;
	REL::Relocation<void (*)(std::byte*)> s_updateSegments;

	// SE 1.5.97: BGSTerrainManager::Update (SE ID 31017, RVA 0x4B2960) +0x26D calls SE ID 31041
	// (RVA 0x4B3B90, 0x70 bytes) with (this, node, a3, a4, uint8 on the stack); the AE code hooks
	// the same round-robin update at ID 31802+0x2A1 -> ID 31828. Verified at load.
	struct RoundRobinUpdate
	{
		static void thunk(std::byte* a_manager, std::byte* a_node, void* a_3, void* a_4, std::uint8_t a_5)
		{
			func(a_manager, a_node, a_3, a_4, a_5);
			for (const auto tick : s_ticks)
				tick(a_manager);
		}

		static inline REL::Relocation<decltype(thunk)> func;
	};

}

std::uint32_t TickMs()
{
	// The SE large-reference countdown uses the same counter (SE 523662, RVA 0x2F6B950, added to
	// hideAtMs in SE 17821+0x3B9); CommonLib maps it for SE/AE as GetDurationOfApplicationRunTime.
	return RE::GetDurationOfApplicationRunTime();
}

std::uint32_t CellKey(std::int32_t a_x, std::int32_t a_y)
{
	return static_cast<std::uint16_t>(a_y) | (static_cast<std::uint32_t>(a_x) << 16);
}

bool InstallTerrainTick()
{
	if (s_installed)
		return true;
	// SE 31060 (RVA 0x4B5220): the segment update the AE code calls as ID 31847. Its guard
	// (`[node+0x10]->state & 0x70000000` in {0x30000000, 0x40000000}) and level shift match.
	if (!VerifyFunction(REL::ID(31060), 0x4B5220, "\x48\x89\x4C\x24\x08\x55\x56\x41\x54\x48\x83\xEC"sv, "terrain segment update"))
		return false;
	s_updateSegments = REL::Relocation<void (*)(std::byte*)>{ REL::ID(31060) };
	// Explicit length: the prologue contains a NUL byte (`80 7C 24 50 00`), so use a sized view.
	constexpr std::string_view kCalleeBytes{ "\x40\x53\x48\x83\xEC\x20\x80\x7C\x24\x50\x00\x49\x8B\xC1\x4D\x8B", 16 };
	constexpr HookSpec kSpec{
		.callerRva = 0x4B2960,
		.targetRva = 0x4B3B90,
		.siteRva = 0x4B2BCD,
		.targetBytes = kCalleeBytes,
	};
	if (!HookCall<RoundRobinUpdate>(REL::ID(31017), 0x26D, REL::ID(31041), "terrain tick", kSpec))
		return false;
	s_installed = true;
	return true;
}

void AddTerrainTick(TerrainTick a_tick)
{
	s_ticks.push_back(a_tick);
}

RE::TESWorldSpace* TerrainWorld(std::byte* a_manager)
{
	// SE 31017 does `mov rax,[rcx+8]; test byte [rax+0xA0],0x40` (TESWorldSpace flags at +0xA0).
	return *reinterpret_cast<RE::TESWorldSpace**>(a_manager + 0x8);
}

const std::byte* LoadedObjectBlock(std::byte* a_manager, std::uint32_t a_cellKey)
{
	// SE 31017 passes `[this+0x10]` to the recursive quadtree walker SE 31063, so +0x10 is the root.
	auto* root = *reinterpret_cast<std::byte**>(a_manager + 0x10);
	if (!root)
		return nullptr;
	const auto x = static_cast<std::int16_t>(a_cellKey >> 16), y = static_cast<std::int16_t>(a_cellKey & 0xFFFF);
	auto* node = LodNode::Find(root, x, y);
	return node ? LodNode::LoadedBlock(node) : nullptr;
}

std::vector<const std::byte*> RefreshCellSegments(std::byte* a_manager, std::span<const std::uint32_t> a_cells)
{
	std::vector<const std::byte*> reached(a_cells.size(), nullptr);
	auto* root = *reinterpret_cast<std::byte**>(a_manager + 0x10);
	if (!root || a_cells.empty() || !s_updateSegments.address())
		return reached;
	std::vector<std::byte*> nodes;
	for (std::size_t i = 0; i < a_cells.size(); ++i) {
		const auto x = static_cast<std::int16_t>(a_cells[i] >> 16), y = static_cast<std::int16_t>(a_cells[i] & 0xFFFF);
		auto* node = LodNode::Find(root, x, y);
		const auto* block = node ? LodNode::LoadedBlock(node) : nullptr;
		if (!block)
			continue;
		reached[i] = block;
		if (std::ranges::find(nodes, node) == nodes.end())
			nodes.push_back(node);
	}
	for (auto* node : nodes)
		s_updateSegments(node);
	return reached;
}

}
