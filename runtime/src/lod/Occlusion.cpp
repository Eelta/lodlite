#include "lod/Occlusion.h"

#include "engine/CallHook.h"
#include "engine/TerrainLod.h"
#include "util/GamePath.h"
#include "util/Profile.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Skyrim SE 1.5.97-only port of upstream v0.7.0-alpha e1738e5 (Occlusion.cpp was added in 0.6.7).
// Upstream is multi-runtime and writes its engine references as RelocationID(SE, AE):
//   * BGSTerrainNode::Update          SE 31048 (RVA 0x4B3F60)  / AE 31835 (0x50FE10)
//   * BGSTerrainNode::CheckVisibility SE 31073 (RVA 0x4B60B0)  / AE 31865 (0x512160)
//     calls inside Update: SE +0x49 (a3 = 0) / +0x5B (a3 = 1); AE +0x117 / +0x129
//   * world-map occlusion flag        SE 508303 (RVA 0x1DECA91) / AE 379910 (0x200FF89)
//   * camera above max height         SE 516109 (RVA 0x2F23CB1) / AE 402260 (0x315B6A1)
// This SE-only fork uses the SE addresses directly and keeps the local 0.6.5 SE fail-closed gate
// (upstream 0.7.0's generic HookCall scans for E8 targets and chains a site another plugin hooked;
// here every address, call site and function prologue is checked before anything is written).
//
// Why these are the SE 1.5.97 twins (independently derived from the installed executable and
// identical to upstream 0.7.0's SE table):
//   * SE 31048 is the recursive BGSTerrainNode::Update called from the SE round-robin tick (SE 31041,
//     CommonLib pair of AE 31828) and from BGSTerrainManager::Update; it calls SE 31073 back-to-back
//     at +0x49 with a_exact = 0 (3x3 neighbourhood preload/unload gate) and +0x5B with a_exact = 1
//     (exact cell show/hide gate). Those are the only two direct callers of SE 31073 in .text.
//   * SE 31073 is CheckVisibility: (node, cell, exact), reads manager from node+0x00, checks the
//     cell interior flag, reads node+0x44 as the node's pre-order index and the exterior cell
//     coordinates, and begins with the same two native bypass gates as upstream's thunk:
//     cmp byte [SE 508303], 0 -> return 1; cmp byte [SE 516109], 0 -> return 1.
//   * SE 508303 is the byte right after BGSTerrainManager::Enabled (SE 508302 / AE 379909, a
//     CommonLib pair); SE 516109 is CommonLib's BGSTerrainManager::CameraAboveMaxHeight()
//     (RELOCATION_ID(516109, 402260)).
//   * SE node numbers are assigned in pre-order: SE 31046/31068 create a node, then its four
//     children in Z order (0,0),(0,1),(1,0),(1,1), each recursively before the next sibling. That is
//     the bit order of the generated .tvdt layout (TvdtLayout::nodeBit: root, then four child
//     subtrees in Z order), so node+0x44 indexes the table bits directly.
// Installation is all-or-nothing: RVAs, both call sites (E8 + rel32 target) and both prologues are
// validated first; any mismatch logs why, hooks nothing and leaves vanilla TVDT in place.

namespace lodlite::lod
{
	namespace
	{
		constexpr char kTvdtFileMagic[8] = { 'L', 'O', 'D', 'T', 'V', 'D', 'T', '1' };
		constexpr std::uint32_t kTvdtFileVersion = 1;

		struct TvdtFileHeader
		{
			char magic[8]{};
			std::uint32_t version = 0;
			std::uint32_t bytesPerCell = 0;
			std::uint32_t nodeCount = 0;
			std::int32_t minX = 0;
			std::int32_t minY = 0;
			std::int32_t width = 0;
			std::int32_t height = 0;
			std::uint32_t cellCount = 0;
			std::uint64_t hash = 0;
		};
		static_assert(sizeof(TvdtFileHeader) == 48);

		struct TvdtTable
		{
			struct QuadTree
			{
				std::int32_t swX = 0;
				std::int32_t swY = 0;
				std::int32_t stride = 0;
				std::int32_t topLevel = 0;
				// 0 = uninitialized, 1 = verified, 2 = rejected (fail open), 3 = initializing
				std::atomic<std::uint8_t> state{ 0 };
			};

			std::string worldName;
			std::uint32_t bytesPerCell = 0;
			std::uint32_t nodeCount = 0;
			std::int32_t minX = 0;
			std::int32_t minY = 0;
			std::int32_t width = 0;
			std::int32_t height = 0;
			std::vector<std::int32_t> index;
			std::vector<std::uint8_t> bits;
			mutable QuadTree tree;

			static std::uint32_t SubtreeNodes(int a_h) noexcept
			{
				return ((1u << (2 * (a_h + 1))) - 1u) / 3u;
			}

			static std::uint32_t ComputeNodeBit(int a_topLevel, int a_level, int a_x, int a_y) noexcept
			{
				const int bx = a_x << a_level;
				const int by = a_y << a_level;
				std::uint32_t bit = 0;
				for (int h = a_topLevel; h > a_level; --h) {
					const int k = h - 1;
					const int child = (((bx >> k) & 1) << 1) | ((by >> k) & 1);
					bit += 1u + static_cast<std::uint32_t>(child) * SubtreeNodes(h - 1);
				}
				return bit;
			}

			// Reads (swX, swY, stride) once from BGSTerrainManager's live root node and
			// self-verifies ComputeNodeBit against a non-root engine node's TVDT bit (+0x44).
			void TryInitQuadTree(std::byte* a_manager, std::byte* a_node, bool a_cullClones) const noexcept
			{
				if (tree.state.load(std::memory_order_acquire) != 0 || !a_manager || !a_node)
					return;
				auto* root = *reinterpret_cast<std::byte* const*>(a_manager + 0x10);
				if (!root || a_node == root)
					return;  // wait for a child node so we verify non-zero Z-order bit math too

				const auto rootSize = (*reinterpret_cast<const std::uint32_t*>(root + 0x40) >> 21) & 0x3FCu;
				const auto rootX = static_cast<std::int32_t>(*reinterpret_cast<const std::int16_t*>(root + 0x48));
				const auto rootY = static_cast<std::int32_t>(*reinterpret_cast<const std::int16_t*>(root + 0x4A));
				const auto nodeSize = (*reinterpret_cast<const std::uint32_t*>(a_node + 0x40) >> 21) & 0x3FCu;
				const auto nodeX = static_cast<std::int32_t>(*reinterpret_cast<const std::int16_t*>(a_node + 0x48));
				const auto nodeY = static_cast<std::int32_t>(*reinterpret_cast<const std::int16_t*>(a_node + 0x4A));
				const auto engineBit = *reinterpret_cast<const std::uint32_t*>(a_node + 0x44);

				std::uint8_t expected = 0;
				if (!tree.state.compare_exchange_strong(expected, 3, std::memory_order_acq_rel))
					return;

				bool ok = false;
				int topLevel = 0;
				if (rootSize >= 4 && rootSize <= 1024 && std::has_single_bit(rootSize) &&
					nodeSize >= 4 && nodeSize < rootSize && std::has_single_bit(nodeSize)) {
					topLevel = std::countr_zero(rootSize) - 2;
					const int nodeLevel = std::countr_zero(nodeSize) - 2;
					const std::int32_t stride = static_cast<std::int32_t>(rootSize);
					const std::int32_t ox = nodeX - rootX;
					const std::int32_t oy = nodeY - rootY;
					const std::int32_t ns = static_cast<std::int32_t>(nodeSize);
					if (SubtreeNodes(topLevel) == nodeCount &&
						ox >= 0 && oy >= 0 && ox < stride && oy < stride &&
						(ox % ns) == 0 && (oy % ns) == 0) {
						const std::uint32_t calcBit = ComputeNodeBit(topLevel, nodeLevel, ox / ns, oy / ns);
						ok = (calcBit == engineBit);
					}
				}

				if (ok) {
					tree.swX = rootX;
					tree.swY = rootY;
					tree.stride = static_cast<std::int32_t>(rootSize);
					tree.topLevel = topLevel;
					tree.state.store(1, std::memory_order_release);
					logger::info("occlusion: verified quadtree for {} (sw={},{} stride={}, clone culling {})",
						worldName, rootX, rootY, rootSize, a_cullClones ? "on" : "off");
				} else {
					tree.state.store(2, std::memory_order_release);
					logger::warn("occlusion: quadtree verification failed for {} (root={},{} size={} node={},{} size={} bit={}): clone culling off for this world",
						worldName, rootX, rootY, rootSize, nodeX, nodeY, nodeSize, engineBit);
				}
			}

			bool test(std::int32_t a_cx, std::int32_t a_cy, std::uint32_t a_bit) const noexcept
			{
				const std::int64_t cx = a_cx, cy = a_cy;
				const std::int64_t x0 = minX, y0 = minY;
				if (cx < x0 || cx >= x0 + width || cy < y0 || cy >= y0 + height)
					return true;
				const auto ix = static_cast<std::size_t>(cx - x0);
				const auto iy = static_cast<std::size_t>(cy - y0);
				const std::int32_t slot = index[iy * static_cast<std::size_t>(width) + ix];
				if (slot < 0 || a_bit >= nodeCount)
					return true;
				const std::uint8_t* row = bits.data() + static_cast<std::size_t>(slot) * static_cast<std::size_t>(bytesPerCell);
				return ((row[a_bit >> 3] >> (a_bit & 7)) & 1u) != 0;
			}
		};

		class TvdtStore
		{
		public:
			const TvdtTable* getIfLoaded(RE::TESWorldSpace* a_world) const noexcept
			{
				if (!a_world)
					return nullptr;
				const RE::FormID id = a_world->GetFormID();
				std::shared_lock lock(mutex_);
				if (const auto it = worlds_.find(id); it != worlds_.end())
					return it->second.get();
				return nullptr;
			}

			const TvdtTable* get(RE::TESWorldSpace* a_world)
			{
				if (!a_world)
					return nullptr;
				const RE::FormID id = a_world->GetFormID();
				{
					std::shared_lock lock(mutex_);
					if (const auto it = worlds_.find(id); it != worlds_.end())
						return it->second.get();
				}
				std::unique_lock lock(mutex_);
				if (const auto it = worlds_.find(id); it != worlds_.end())
					return it->second.get();
				auto table = load(a_world);
				const TvdtTable* ptr = table.get();
				worlds_.emplace(id, std::move(table));
				return ptr;
			}

		private:
			static std::unique_ptr<TvdtTable> load(RE::TESWorldSpace* a_world)
			{
				const char* edid = a_world->GetFormEditorID();
				if (!edid || !*edid)
					return nullptr;
				const std::string path = std::format("Data\\lodlite\\{}.tvdt", edid);
				std::ifstream in(lodlite::util::GamePath(path), std::ios::binary | std::ios::ate);
				if (!in) {
					logger::info("occlusion: no {} (using vanilla TVDT)", path);
					return nullptr;
				}
				const auto endPos = in.tellg();
				if (endPos < 0) {
					logger::warn("occlusion: unreadable size for {} (using vanilla TVDT)", path);
					return nullptr;
				}
				const auto fileSize = static_cast<std::uint64_t>(endPos);
				in.seekg(0, std::ios::beg);
				TvdtFileHeader hdr{};
				if (fileSize < sizeof(hdr) || !in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
					logger::warn("occlusion: unreadable header in {} (using vanilla TVDT)", path);
					return nullptr;
				}
				if (std::memcmp(hdr.magic, kTvdtFileMagic, sizeof(kTvdtFileMagic)) != 0 || hdr.version != kTvdtFileVersion) {
					logger::warn("occlusion: unsupported format/version {} in {} (using vanilla TVDT)", hdr.version, path);
					return nullptr;
				}
				if (hdr.width <= 0 || hdr.height <= 0 || hdr.bytesPerCell == 0 || hdr.nodeCount == 0 ||
					hdr.nodeCount > static_cast<std::uint64_t>(hdr.bytesPerCell) * 8ull ||
					hdr.cellCount > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
					logger::warn("occlusion: invalid geometry in {} (using vanilla TVDT)", path);
					return nullptr;
				}
				const std::uint64_t gridCells = static_cast<std::uint64_t>(hdr.width) * static_cast<std::uint64_t>(hdr.height);
				const std::uint64_t indexBytes = gridCells * sizeof(std::int32_t);
				const std::uint64_t bitsBytes = static_cast<std::uint64_t>(hdr.cellCount) * static_cast<std::uint64_t>(hdr.bytesPerCell);
				if (gridCells > 1024ull * 1024ull || fileSize != sizeof(hdr) + indexBytes + bitsBytes) {
					logger::warn("occlusion: size mismatch in {} (using vanilla TVDT)", path);
					return nullptr;
				}

				auto t = std::make_unique<TvdtTable>();
				t->worldName = edid;
				t->bytesPerCell = hdr.bytesPerCell;
				t->nodeCount = hdr.nodeCount;
				t->minX = hdr.minX;
				t->minY = hdr.minY;
				t->width = hdr.width;
				t->height = hdr.height;
				t->index.resize(static_cast<std::size_t>(gridCells));
				t->bits.resize(static_cast<std::size_t>(bitsBytes));
				if (!in.read(reinterpret_cast<char*>(t->index.data()), static_cast<std::streamsize>(indexBytes)) ||
					!in.read(reinterpret_cast<char*>(t->bits.data()), static_cast<std::streamsize>(bitsBytes))) {
					logger::warn("occlusion: read failed on {} (using vanilla TVDT)", path);
					return nullptr;
				}
				const auto maxSlot = static_cast<std::int32_t>(hdr.cellCount);
				for (std::int32_t& slot : t->index) {
					if (slot < -1 || slot >= maxSlot)
						slot = -1;
				}
				logger::info("occlusion: loaded {} ({} cells, {}x{} from {},{})", path, hdr.cellCount, hdr.width, hdr.height, hdr.minX, hdr.minY);
				return t;
			}

			mutable std::shared_mutex mutex_;
			std::unordered_map<RE::FormID, std::unique_ptr<TvdtTable>> worlds_;
		};

		TvdtStore s_store;
		bool s_installed = false;
		bool s_cullClones = true;

		RE::TESWorldSpace* ResolveLodWorld(RE::TESWorldSpace* a_world) noexcept
		{
			auto* w = a_world;
			for (int depth = 0; w && depth < 8 && w->parentWorld != nullptr &&
				w->parentUseFlags.any(RE::TESWorldSpace::ParentUseFlag::kUseLODData); ++depth) {
				w = w->parentWorld;
			}
			return w;
		}

		using CheckVisFn = std::uint8_t (*)(std::byte*, RE::TESObjectCELL*, std::uint8_t);

		std::uint8_t checkVisibility(std::byte* a_node, RE::TESObjectCELL* a_cell, std::uint8_t a_exact,
			const REL::Relocation<CheckVisFn>& a_orig)
		{
			if (!s_installed)
				return a_orig(a_node, a_cell, a_exact);
			prof::Scope profScope(prof::Bucket::kOcclusion);
			// Skyrim's native occlusion bypass gates (SE 1.5.97):
			//   SE 508303 (AE 379910, RVA 0x1DECA91): cleared while World Map is open, reset to 1 on close.
			//   SE 516109 (AE 402260, RVA 0x2F23CB1 = BGSTerrainManager::CameraAboveMaxHeight()):
			//   set while camera is above MHDT + threshold (flying/dragons).
			// SE CheckVisibility itself opens with exactly these two byte tests.
			static REL::Relocation<const std::uint8_t*> enableOcclusion{ REL::ID(508303) };
			static REL::Relocation<const std::uint8_t*> cameraAboveMax{ REL::ID(516109) };
			if (*enableOcclusion == 0 || *cameraAboveMax != 0)
				return 1;
			if (!a_node || !a_cell)
				return a_orig(a_node, a_cell, a_exact);
			auto* manager = *reinterpret_cast<std::byte* const*>(a_node);
			auto* world = manager ? ResolveLodWorld(engine::TerrainWorld(manager)) : nullptr;
			const TvdtTable* table = world ? s_store.get(world) : nullptr;
			if (!table)
				return a_orig(a_node, a_cell, a_exact);
			table->TryInitQuadTree(manager, a_node, s_cullClones);
			if (a_cell->IsInteriorCell())
				return 1;
			const auto* xy = a_cell->GetCoordinates();
			if (!xy)
				return 1;
			const std::uint32_t bit = *reinterpret_cast<const std::uint32_t*>(a_node + 0x44);
			if (a_exact != 0)
				return table->test(xy->cellX, xy->cellY, bit) ? 1 : 0;
			for (std::int32_t dy = -1; dy <= 1; ++dy)
				for (std::int32_t dx = -1; dx <= 1; ++dx)
					if (table->test(xy->cellX + dx, xy->cellY + dy, bit))
						return 1;
			return 0;
		}

		// SE 1.5.97 ABI constants (AE equivalents from upstream 0.7.0 in the comments).
		inline constexpr std::uint64_t kUpdateRva = 0x4B3F60;        // SE 31048 / AE 31835 BGSTerrainNode::Update
		inline constexpr std::uint64_t kCheckVisRva = 0x4B60B0;      // SE 31073 / AE 31865 BGSTerrainNode::CheckVisibility
		inline constexpr std::uint64_t kPreloadSiteRva = 0x4B3FA9;   // SE update +0x49  (AE +0x117): a3 = 0
		inline constexpr std::uint64_t kShowSiteRva = 0x4B3FBB;      // SE update +0x5B  (AE +0x129): a3 = 1
		inline constexpr std::uint64_t kWorldMapFlagRva = 0x1DECA91; // SE 508303 / AE 379910
		inline constexpr std::uint64_t kCameraAboveMaxRva = 0x2F23CB1;  // SE 516109 / AE 402260

		inline constexpr char kUpdatePrologue[] =
			"\x44\x89\x4C\x24\x20\x4C\x89\x44\x24\x18\x48\x89\x54\x24\x10\x53\x55\x56\x57\x48\x83\xEC\x48";
		inline constexpr std::size_t kUpdatePrologueSize = 23;
		// The last 7 bytes are the first native gate: cmp byte [rip+0x19369D2], 0 -> SE 508303.
		inline constexpr char kCheckVisPrologue[] =
			"\x40\x53\x56\x57\x48\x83\xEC\x40\x80\x3D\xD2\x69\x93\x01\x00";
		inline constexpr std::size_t kCheckVisPrologueSize = 15;

		// Two call sites to BGSTerrainNode::CheckVisibility (SE 31073) inside BGSTerrainNode::Update
		// (SE 31048): +0x49: a3 = 0 (3x3 cell neighborhood preload/unload gate);
		// +0x5B: a3 = 1 (exact cell show/hide gate).
		struct CheckVisPreload
		{
			static std::uint8_t thunk(std::byte* a_node, RE::TESObjectCELL* a_cell, std::uint8_t a_exact)
			{
				return checkVisibility(a_node, a_cell, a_exact, func);
			}
			static inline REL::Relocation<CheckVisFn> func;
		};

		struct CheckVisShow
		{
			static std::uint8_t thunk(std::byte* a_node, RE::TESObjectCELL* a_cell, std::uint8_t a_exact)
			{
				return checkVisibility(a_node, a_cell, a_exact, func);
			}
			static inline REL::Relocation<CheckVisFn> func;
		};

		constexpr std::string_view kCheckVisBytes{ kCheckVisPrologue, kCheckVisPrologueSize };
		constexpr engine::HookSpec kPreloadSpec{
			.callerRva = kUpdateRva,
			.targetRva = kCheckVisRva,
			.siteRva = kPreloadSiteRva,
			.targetBytes = kCheckVisBytes,
		};
		constexpr engine::HookSpec kShowSpec{
			.callerRva = kUpdateRva,
			.targetRva = kCheckVisRva,
			.siteRva = kShowSiteRva,
			.targetBytes = kCheckVisBytes,
		};

		// Pre-validates one call site without writing to it, so a mismatch on either site leaves
		// both untouched (HookCall repeats the same checks immediately before installing).
		bool VerifySite(REL::ID a_caller, std::ptrdiff_t a_offset, REL::ID a_target, std::uint64_t a_siteRva,
			std::uint64_t a_targetRva, std::string_view a_what)
		{
			if (a_caller.offset() != kUpdateRva || a_target.offset() != kCheckVisRva || a_targetRva != kCheckVisRva) {
				logger::error("{}: SE 1.5.97 ABI check failed (Address Library RVA mismatch); hook NOT installed", a_what);
				return false;
			}
			const REL::Relocation<std::uintptr_t> site{ a_caller, a_offset };
			if (site.address() - REL::Module::get().base() != a_siteRva) {
				logger::error("{}: SE 1.5.97 ABI check failed (call-site RVA is 0x{:X}, expected 0x{:X}); hook NOT installed", a_what,
					site.address() - REL::Module::get().base(), a_siteRva);
				return false;
			}
			const auto* p = reinterpret_cast<const std::uint8_t*>(site.address());
			if (p[0] != 0xE8) {
				logger::error("{}: SE 1.5.97 ABI check failed (site is not a 5-byte E8 call; another plugin may have hooked it); hook NOT installed", a_what);
				return false;
			}
			std::int32_t rel = 0;
			std::memcpy(&rel, p + 1, sizeof rel);
			if (reinterpret_cast<std::uintptr_t>(p + 5 + rel) != a_target.address()) {
				logger::error("{}: SE 1.5.97 ABI check failed (call destination is not the recorded callee); hook NOT installed", a_what);
				return false;
			}
			return true;
		}
	}

	bool InstallOcclusion(bool a_cullClones)
	{
		s_cullClones = a_cullClones;
		if (s_installed)
			return true;

		// Verify everything before either hook is written: fail-closed, never chain unknown targets.
		const bool updateOk = engine::VerifyFunction(REL::ID(31048), kUpdateRva,
			std::string_view(kUpdatePrologue, kUpdatePrologueSize), "occlusion update");
		const bool checkOk = engine::VerifyFunction(REL::ID(31073), kCheckVisRva,
			std::string_view(kCheckVisPrologue, kCheckVisPrologueSize), "occlusion CheckVisibility");
		bool flagsOk = true;
		if (REL::ID(508303).offset() != kWorldMapFlagRva) {
			logger::error("occlusion: SE 1.5.97 ABI check failed (world-map occlusion flag ID 508303 RVA is 0x{:X}, expected 0x{:X}); hook NOT installed",
				REL::ID(508303).offset(), kWorldMapFlagRva);
			flagsOk = false;
		}
		if (REL::ID(516109).offset() != kCameraAboveMaxRva) {
			logger::error("occlusion: SE 1.5.97 ABI check failed (camera-above-max flag ID 516109 RVA is 0x{:X}, expected 0x{:X}); hook NOT installed",
				REL::ID(516109).offset(), kCameraAboveMaxRva);
			flagsOk = false;
		}
		const bool preloadSiteOk = VerifySite(REL::ID(31048), 0x49, REL::ID(31073), kPreloadSiteRva, kCheckVisRva, "occlusion preload");
		const bool showSiteOk = VerifySite(REL::ID(31048), 0x5B, REL::ID(31073), kShowSiteRva, kCheckVisRva, "occlusion visibility");
		if (!updateOk || !checkOk || !flagsOk || !preloadSiteOk || !showSiteOk) {
			logger::warn("occlusion: SE 1.5.97 ABI gate not satisfied; using vanilla TVDT");
			return false;
		}

		const bool h0 = engine::HookCall<CheckVisPreload>(REL::ID(31048), 0x49, REL::ID(31073), "occlusion preload", kPreloadSpec);
		const bool h1 = engine::HookCall<CheckVisShow>(REL::ID(31048), 0x5B, REL::ID(31073), "occlusion visibility", kShowSpec);
		s_installed = h0 && h1;
		if (s_installed)
			logger::info("occlusion: hooked BGSTerrainNode::CheckVisibility (SE 1.5.97: ID 31048 +0x49/+0x5B -> ID 31073)");
		return s_installed;
	}

	bool OcclusionCullingActive() noexcept
	{
		if (!s_installed || !s_cullClones)
			return false;
		static REL::Relocation<const std::uint8_t*> enableOcclusion{ REL::RelocationID(508303, 379910) };
		static REL::Relocation<const std::uint8_t*> cameraAboveMax{ REL::RelocationID(516109, 402260) };
		if (*enableOcclusion == 0 || *cameraAboveMax != 0)
			return false;
		if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->IsInFreeCameraMode())
			return false;
		return true;
	}

	bool CurrentEyeCell(std::int32_t& a_outX, std::int32_t& a_outY) noexcept
	{
		constexpr float kCellSize = 4096.0f;
		if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
			const auto& p = cam->cameraRoot->world.translate;
			if (std::isfinite(p.x) && std::isfinite(p.y)) {
				a_outX = static_cast<std::int32_t>(std::floor(p.x / kCellSize));
				a_outY = static_cast<std::int32_t>(std::floor(p.y / kCellSize));
				return true;
			}
		}
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			const auto p = player->GetPosition();
			if (std::isfinite(p.x) && std::isfinite(p.y)) {
				a_outX = static_cast<std::int32_t>(std::floor(p.x / kCellSize));
				a_outY = static_cast<std::int32_t>(std::floor(p.y / kCellSize));
				return true;
			}
		}
		return false;
	}

	bool IsCellVisible(RE::TESWorldSpace* a_world, std::int32_t a_eyeX, std::int32_t a_eyeY,
		std::int32_t a_targetX, std::int32_t a_targetY, bool a_exact) noexcept
	{
		if (!a_world || !OcclusionCullingActive())
			return true;
		// Never cull anything within 2 cells of the camera (covers loaded cells and immediate surroundings).
		if (std::abs(a_targetX - a_eyeX) <= 2 && std::abs(a_targetY - a_eyeY) <= 2)
			return true;

		RE::TESWorldSpace* lodWorld = ResolveLodWorld(a_world);
		const TvdtTable* table = s_store.getIfLoaded(lodWorld);
		if (!table || table->tree.state.load(std::memory_order_acquire) != 1)
			return true;

		const std::int32_t ox = a_targetX - table->tree.swX;
		const std::int32_t oy = a_targetY - table->tree.swY;
		const std::int32_t stride = table->tree.stride;
		if (ox < 0 || oy < 0 || ox >= stride || oy >= stride)
			return true;

		const std::int32_t bx = ox >> 2;
		const std::int32_t by = oy >> 2;
		const std::int32_t maxB = (stride >> 2) - 1;
		const int topLevel = table->tree.topLevel;

		auto testBlock = [&](std::int32_t a_bx, std::int32_t a_by) noexcept -> bool {
			if (a_bx < 0 || a_by < 0 || a_bx > maxB || a_by > maxB)
				return true;
			const std::uint32_t bit = TvdtTable::ComputeNodeBit(topLevel, 0, a_bx, a_by);
			if (a_exact)
				return table->test(a_eyeX, a_eyeY, bit);
			for (std::int32_t dy = -1; dy <= 1; ++dy)
				for (std::int32_t dx = -1; dx <= 1; ++dx)
					if (table->test(a_eyeX + dx, a_eyeY + dy, bit))
						return true;
			return false;
		};

		if (testBlock(bx, by))
			return true;
		// Guard LOD4 (4x4 cell) block boundaries: a large/tall mesh whose pivot sits on cell 0 or 3
		// of an occluded block can protrude into an adjacent visible block.
		const std::int32_t lx = ox & 3;
		const std::int32_t ly = oy & 3;
		const std::int32_t adjX = (lx == 0) ? -1 : (lx == 3 ? 1 : 0);
		const std::int32_t adjY = (ly == 0) ? -1 : (ly == 3 ? 1 : 0);
		if (adjX != 0 && testBlock(bx + adjX, by))
			return true;
		if (adjY != 0 && testBlock(bx, by + adjY))
			return true;
		if (adjX != 0 && adjY != 0 && testBlock(bx + adjX, by + adjY))
			return true;
		return false;
	}
}
