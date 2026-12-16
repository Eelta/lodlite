#include "Cli.h"
#include "WorldInputs.h"

#include "LodSettings.h"
#include "ObjectChunk.h"
#include "OcclusionCompute.h"
#include "LodOutput.h"
#include "OcclusionTree.h"
#include "TerrainTile.h"
#include "ImageIo.h"
#include "ImageOps.h"
#include "util/Parallel.h"
#include "util/Text.h"
#include "vfs/Mo2Assets.h"
#include "world/Occlusion.h"
#include "world/Terrain.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <print>
#include <ranges>
#include <stdexcept>

namespace lodlite::cli {

namespace {

	// The load order's worldspace (id, record) a plugin's occlusion data belongs to; null when its plugin is not loaded.
	std::pair<uint32_t, const world::Worldspace*> worldOf(const WorldInputs& in, const world::WorldOcclusion& w)
	{
		const int i = in.lo.find(w.plugin);
		if (i < 0)
			return {};
		const auto& masters = in.lo.entry(i).plugin.masters();
		const auto it = in.model.worlds.find(in.lo.globalize(i, uint32_t(masters.size()) << 24 | w.objectId));
		return it == in.model.worlds.end() ? std::pair<uint32_t, const world::Worldspace*>{} : std::pair{it->first, &it->second};
	}

	// A cell's level-0 blocks, north up, 4 px each: shown by both white, by them only red (we
	// miss it), by us only blue, by neither the ground's shade (dark low, light high); the
	// cell's own block green.
	render::Image agreementImage(const lod::OcclusionSolver& solver, const world::CellOcclusion& cell, std::span<const uint8_t> ours)
	{
		constexpr uint32_t px = 4;
		const auto& layout = solver.layout();
		const int n = layout.side(0);
		const auto own = solver.blockOf(cell.x, cell.y);
		render::Image img(n * px, n * px);
		for (int by = 0; by < n; ++by)
			for (int bx = 0; bx < n; ++bx) {
				const size_t bit = layout.nodeBit(0, bx, by);
				const bool o = lod::tvdtBit(ours, bit), t = lod::tvdtBit(cell.tvdt, bit);
				const auto g = uint8_t(std::clamp((solver.blockHeight(bx, by) + 4000.0f) / 40000.0f * 160.0f, 0.0f, 160.0f));
				using Rgba = std::array<uint8_t, 4>;
				const Rgba c = own == std::array{bx, by} ? Rgba{0, 220, 0, 255}
					: o && t ? Rgba{255, 255, 255, 255} : t ? Rgba{230, 30, 30, 255} : o ? Rgba{40, 90, 255, 255} : Rgba{g, g, g, 255};
				render::fillRect(img, bx * px, (n - 1 - by) * px, px, c);
			}
		return img;
	}

	// One number of --occ.
	template <class T>
	T occValue(std::string_view key, std::string_view v)
	{
		T r{};
		const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), r);
		if (ec != std::errc{} || end != v.data() + v.size())
			throw std::runtime_error(std::format("--occ {}: not a number: {}", key, v));
		return r;
	}

	// The finest object LOD chunks (.bto) of a world in an output folder, in world units; tree
	// billboard shapes only with trees (cards, not solid).
	std::vector<nif::Mesh> objectLod(const fs::path& output, const std::string& world, bool trees, unsigned threads)
	{
		auto files = lod::objectChunkFiles(output / "meshes" / "terrain" / vfs::normalizePath(world) / "objects", world);
		if (files.empty())
			return {};
		const int finest = std::ranges::min(files, {}, [](const auto& f) { return f.first.level; }).first.level;
		std::erase_if(files, [&](const auto& f) { return f.first.level != finest; });
		std::vector<std::vector<nif::Mesh>> read(files.size());
		parallelFor(files.size(), threads, [&](size_t i) {
			if (auto m = nif::readMeshes(readFile(files[i].second)))
				read[i] = std::move(*m);
		});
		std::vector<nif::Mesh> all;
		for (auto& r : read)
			for (auto& m : r)
				if (trees || !m.name.starts_with("treepassthru"))
					all.push_back(std::move(m));
		return all;
	}

	// --occ "radius=100,clearance=3072,eye=0,targets=32,samples=4,block=1,noland=<height>,lodwater=1": any of them, the rest default
	// (ranges are checked by lod::OcclusionSolver).
	lod::OcclusionSettings occlusionSettings(std::string_view text)
	{
		lod::OcclusionSettings s;
		for (const auto part : std::views::split(text, ',')) {
			const std::string_view kv(part.begin(), part.end());
			if (kv.empty())
				continue;
			const size_t eq = kv.find('=');
			if (eq == kv.npos)
				throw std::runtime_error(std::format("--occ: {} is not key=value", kv));
			const auto key = kv.substr(0, eq), value = kv.substr(eq + 1);
			if (key == "radius") s.radiusCells = occValue<int>(key, value);
			else if (key == "clearance") s.clearance = occValue<float>(key, value);
			else if (key == "eye") s.eyeHeight = occValue<float>(key, value);
			else if (key == "targets") s.targetPoints = occValue<int>(key, value);
			else if (key == "samples") s.samplesPerCell = occValue<int>(key, value);
			else if (key == "block") s.objectsBlock = occValue<int>(key, value) != 0;
			else if (key == "noland") s.noLandHeight = occValue<float>(key, value);  // checked finite by the solver
			else if (key == "lodwater") s.terrainLodWater = occValue<int>(key, value) != 0;
			else throw std::runtime_error(std::format("--occ: unknown key {}", key));
		}
		return s;
	}

	// Bits of our TVDT against the plugin's, per tree level: {shown by them, hidden by us (a hole
	// risk); shown by us, hidden by them (drawn for nothing); shown by them}.
	using Counts = std::array<size_t, 3>;
	struct Agreement {
		std::vector<Counts> levels;
		// Adds one cell; returns its level-0 counts.
		Counts add(const lod::TvdtLayout& layout, std::span<const uint8_t> ours, std::span<const uint8_t> theirs)
		{
			levels.resize(layout.topLevel() + 1);
			Counts cell0{};
			for (int level = 0; level <= layout.topLevel(); ++level) {
				const Counts before = levels[level];
				for (int y = 0, n = layout.side(level); y < n; ++y)
					for (int x = 0; x < n; ++x) {
						const size_t bit = layout.nodeBit(level, x, y);
						const bool o = lod::tvdtBit(ours, bit), t = lod::tvdtBit(theirs, bit);
						auto& c = levels[level];
						c[0] += t && !o, c[1] += o && !t, c[2] += t;
					}
				if (level == 0)
					cell0 = {levels[0][0] - before[0], levels[0][1] - before[1], levels[0][2] - before[2]};
			}
			return cell0;
		}
	};

}

// Occlusion data in a plugin (--compare, e.g. Occlusion.esp) read with the layout of each world's
// LODSettings tree (a child world drawn through its parent's LOD: the parent's): cells, visible blocks, nodes that are
// not the OR of their children (0 when the layout is right), bits past the tree, MHDT. Worlds are
// found through the load order (--world W1,W2 or all); --report: one line per cell. Each cell's TVDT
// is also computed from the load order's terrain (lod/OcclusionCompute; --sample N: N cells spread
// over the world) and compared bit by bit, per level.
int occlusion(const Args& a)
{
	const auto plugin = esp::Plugin::open(a.compare, a.compare.filename().string());
	if (!plugin) {
		std::println(stderr, "error: cannot read {}", a.compare.string());
		return 2;
	}
	const auto occSettings = occlusionSettings(a.occlusion);  // before the long load: a typo fails at once
	const WorldInputs in(a);
	const vfs::Mo2Assets assets(in.mo2, pluginNames(in.files));
	// The terrain LOD tiles' view: the inputs' (lodlite's outputs left out), without --terrainlod-skip
	// too (a second index of the instance, ~1 s).
	if (!a.terrainLod && !a.terrainLodSkip.empty())
		throw std::runtime_error("--terrainlod-skip: needs --terrainlod 1");
	std::optional<vfs::Mo2Instance> tileMo2;
	std::optional<vfs::Mo2Assets> tileAssets;
	if (!a.terrainLodSkip.empty())
		tileAssets.emplace(tileMo2.emplace(lod::openInputs(a.instance, a.profile, a.terrainLodSkip, nullptr, a.mo2)), pluginNames(in.files));
	const vfs::AssetSource& tileSource = tileAssets ? static_cast<const vfs::AssetSource&>(*tileAssets) : assets;
	const auto wanted = worldList(a);
	std::string report = "world\tx\ty\tvisible_blocks\tvisible_nodes\tparent_mismatch\tbits_past_tree\tmhdt_base\tours_blocks\tmissed_blocks\textra_blocks\n";
	std::string clearances = "world\tx\ty\tbx\tby\ttheirs\tclearance\tdistance\ttop\n";  // --clearances
	size_t shown = 0;
	for (const auto& w : world::readOcclusion(*plugin)) {
		const auto [worldId, ws] = worldOf(in, w);
		const std::string name = ws ? ws->editorId : !w.editorId.empty() ? w.editorId : std::format("{}:{:06X}", w.plugin, w.objectId);
		if (w.cells.empty() || (!wanted.empty() && std::ranges::none_of(wanted, [&](const std::string& n) { return iequals(n, name); })))
			continue;
		++shown;
		auto settings = lod::readLodSettings(assets, name);
		std::string treeOf, treeWorld = name;
		if (!settings && ws && ws->parent && (ws->parentFlags & world::kParentUseLod))  // as lod::lodWorlds: shown through the parent
			if (auto p = in.model.worlds.find(ws->parent); p != in.model.worlds.end() && (settings = lod::readLodSettings(assets, p->second.editorId))) {
				treeOf = std::format(", {}'s tree", p->second.editorId);
				treeWorld = p->second.editorId;
			}
		const auto layout = settings ? lod::TvdtLayout::of(*settings) : std::nullopt;
		if (!layout) {
			std::println("{}: {} cells, no LODSettings tree to read them with{}", name, w.cells.size(), ws ? "" : " (worldspace not in the load order)");
			continue;
		}
		// Ours, for the cells that have theirs (or a spread sample of them), from the terrain of the
		// world whose tree it is.
		std::vector<const world::CellOcclusion*> todo;
		for (const auto& c : w.cells)
			if (!c.tvdt.empty())
				todo.push_back(&c);
		if (a.sample > 0 && size_t(a.sample) < todo.size()) {
			std::vector<const world::CellOcclusion*> spread;
			for (int k = 0; k < a.sample; ++k)
				spread.push_back(todo[size_t(k) * todo.size() / a.sample]);
			todo = std::move(spread);
		}
		std::unordered_map<const world::CellOcclusion*, size_t> computed;  // -> index in todo / ours
		std::vector<std::vector<uint8_t>> ours;
		double seconds = 0;
		if (ws) {
			const auto terrain = world::Terrain::build(in.lo, treeOf.empty() ? worldId : ws->parent);
			// The meshes only live while the solver copies their heights into its grid.
			std::chrono::steady_clock::time_point t0;
			const auto solver = [&] {
				const auto objects = a.objects.empty() ? std::vector<nif::Mesh>{} : objectLod(a.objects, treeWorld, a.withTrees, a.threads);
				const auto tiles = a.terrainLod ? lod::readTerrainLodBeyondLand(tileSource, treeWorld, *settings, terrain, a.threads) : std::vector<std::vector<lod::TerrainTile>>{};
				lod::OcclusionHeights heights;
				for (const auto& m : objects)
					heights.objects.push_back({m.positions, m.triangles});
				for (const auto& level : tiles) {
					auto& surfaces = heights.terrainLod.emplace_back();
					for (const auto& t : level)
						surfaces.push_back({t.positions, t.triangles});
				}
				t0 = std::chrono::steady_clock::now();
				lod::OcclusionSolver s(terrain, *settings, occSettings, heights);
				if (!a.objects.empty())
					std::println("  objects: {} shapes from {}, {} samples raised", objects.size(), a.objects.string(), s.objectSamples());
				if (a.terrainLod)
					std::println("  terrain LOD: {} tiles beyond LAND, {} samples without LAND covered{}", std::ranges::fold_left(tiles, size_t(0), [](size_t n, const auto& l) { return n + l.size(); }),
						s.terrainLodSamples(), tiles.empty() ? " (none installed: cells without LAND at their water)" : "");
				return s;
			}();
			ours.resize(todo.size());
			parallelFor(todo.size(), a.threads, [&](size_t k) { ours[k] = solver.tvdt(todo[k]->x, todo[k]->y); });
			seconds = secondsSince(t0);
			for (size_t k = 0; k < todo.size(); ++k)
				computed[todo[k]] = k;
			if (!a.clearances.empty()) {  // --clearances: what each block needs to be seen, and whether the plugin shows it
				std::vector<std::vector<float>> need(todo.size());
				parallelFor(todo.size(), a.threads, [&](size_t k) { need[k] = solver.clearances(todo[k]->x, todo[k]->y, 30000.0f); });
				const int side = solver.layout().side(0);
				for (size_t k = 0; k < todo.size(); ++k)
					for (int i = 0; i < side * side; ++i) {
						const int bx = i % side, by = i / side;
						if (!std::isnan(need[k][i]))
							clearances += std::format("{}\t{}\t{}\t{}\t{}\t{}\t{:.0f}\t{:.1f}\t{:.0f}\n", name, todo[k]->x, todo[k]->y, bx, by,
								int(lod::tvdtBit(todo[k]->tvdt, solver.layout().nodeBit(0, bx, by))), std::max(need[k][i], -99999.0f),
								solver.blockDistance(todo[k]->x, todo[k]->y, bx, by), solver.blockHeight(bx, by));
					}
			}
			if (!a.out.empty()) {  // --out: per computed cell, its blocks on the ground's shade
				fs::create_directories(a.out);
				for (size_t k = 0; k < todo.size(); ++k)
					render::savePng(agreementImage(solver, *todo[k], ours[k]), a.out / std::format("{}_{}_{}.png", name, todo[k]->x, todo[k]->y));
			}
		}
		Agreement agree;
		size_t tvdt = 0, mhdt = 0, wrongSize = 0, mismatch = 0, mismatchCells = 0, pastTree = 0, blocks = 0;
		for (const auto& c : w.cells) {
			mhdt += !c.mhdt.empty();
			if (c.tvdt.empty())
				continue;
			++tvdt;
			const auto s = lod::summarizeTvdt(*layout, c.tvdt);
			wrongSize += !s.sizeOk;
			mismatch += s.parentMismatch;
			mismatchCells += s.parentMismatch > 0;
			pastTree += s.bitsPastTree;
			blocks += s.visibleBlocks;
			const std::string base = c.mhdt.size() >= 4 ? std::format("{:.0f}", esp::rd<float>(c.mhdt, 0)) : "-";
			std::string mine = "-\t-\t-";
			if (const auto k = computed.find(&c); k != computed.end()) {
				const auto b0 = agree.add(*layout, ours[k->second], c.tvdt);
				mine = std::format("{}\t{}\t{}", lod::summarizeTvdt(*layout, ours[k->second]).visibleBlocks, b0[0], b0[1]);
			}
			report += std::format("{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", name, c.x, c.y, s.visibleBlocks, s.visibleNodes, s.parentMismatch, s.bitsPastTree, base, mine);
		}
		const size_t leaves = size_t(layout->side(0)) * layout->side(0);
		std::println("{}: stride {}{} (root level {}, {} nodes, {} bytes); {} cells with TVDT ({} other size), {} with MHDT; visible blocks {:.1f}% on average; "
			"nodes not the OR of their children {} in {} cells; bits past the tree {}",
			name, layout->stride(), treeOf, layout->topLevel(), layout->nodes(), layout->byteCount(), tvdt, wrongSize, mhdt,
			tvdt ? 100.0 * blocks / (double(tvdt) * leaves) : 0.0, mismatch, mismatchCells, pastTree);
		if (!computed.empty()) {
			std::println("  computed {} cells in {:.1f} s; per level (their shown bits hidden by us / our shown bits hidden by them / their shown bits):", computed.size(), seconds);
			for (size_t level = 0; level < agree.levels.size(); ++level) {
				const auto& [missed, extra, theirs] = agree.levels[level];
				std::println("    level {} ({} cells): missed {} ({:.2f}%), extra {} ({:.2f}% of theirs), theirs {}", level, 4 << level, missed,
					theirs ? 100.0 * missed / theirs : 0.0, extra, theirs ? 100.0 * extra / theirs : 0.0, theirs);
			}
		}
	}
	if (!shown)
		std::println("no worldspace {} with occlusion data in {}", a.world, a.compare.string());
	if (!a.report.empty()) {
		writeFile(a.report, report);
		std::println("report {}", a.report.string());
	}
	if (!a.clearances.empty())
		writeFile(a.clearances, clearances);
	return 0;
}

}
