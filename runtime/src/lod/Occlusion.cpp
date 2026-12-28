#include "lod/Occlusion.h"

#include "engine/CallHook.h"
#include "engine/TerrainLod.h"
#include "util/GamePath.h"
#include "util/Profile.h"

#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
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
			std::uint32_t bytesPerCell = 0;
			std::uint32_t nodeCount = 0;
			std::int32_t minX = 0;
			std::int32_t minY = 0;
			std::int32_t width = 0;
			std::int32_t height = 0;
			std::vector<std::int32_t> index;
			std::vector<std::uint8_t> bits;

			bool test(std::int32_t a_cx, std::int32_t a_cy, std::uint32_t a_bit) const noexcept
			{
				if (a_cx < minX || a_cx >= minX + width || a_cy < minY || a_cy >= minY + height)
					return true;
				const auto ix = static_cast<std::size_t>(a_cx - minX);
				const auto iy = static_cast<std::size_t>(a_cy - minY);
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
				const auto fileSize = static_cast<std::uint64_t>(in.tellg());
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
					hdr.nodeCount > hdr.bytesPerCell * 8u) {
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

			std::shared_mutex mutex_;
			std::unordered_map<RE::FormID, std::unique_ptr<TvdtTable>> worlds_;
		};

		TvdtStore s_store;
		bool s_installed = false;

		using CheckVisFn = std::uint8_t (*)(std::byte*, RE::TESObjectCELL*, std::uint8_t);

		std::uint8_t checkVisibility(std::byte* a_node, RE::TESObjectCELL* a_cell, std::uint8_t a_exact,
			const REL::Relocation<CheckVisFn>& a_orig)
		{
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
			auto* world = manager ? engine::TerrainWorld(manager) : nullptr;
			const TvdtTable* table = world ? s_store.get(world) : nullptr;
			if (!table)
				return a_orig(a_node, a_cell, a_exact);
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

	bool InstallOcclusion()
	{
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
}
