#include "Cli.h"
#include "WorldInputs.h"
#include "util/Text.h"

#include "Gpu.h"
#include "ImageIo.h"
#include "Nif.h"
#include "ObjectChunk.h"
#include "ViewBaker.h"
#include "LodCompare.h"
#include "OracleDiff.h"
#include "WorldLod.h"
#include "vfs/Mo2Assets.h"
#include "world/Terrain.h"

#include <chrono>
#include <map>
#include <ostream>
#include <print>
#include <ranges>
#include <tuple>

namespace lodlite::cli {

// Our per-ref LOD choice at each level against DynDOLOD's export (witness, not target).
// Renders our object LOD chunks and a reference generator's (DynDOLOD) with the same cameras,
// ranks chunks by how much they differ and names the reference's refs where only it has surface.
int lodcompare(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	const auto& mo2 = in->mo2;
	const auto& lo = in->lo;
	const uint32_t worldId = in->worldId;
	const auto names = pluginNames(in->files);
	vfs::Mo2Assets assets(mo2, names);
	// Views are framed on the heights the game can show: terrain from 512 under its lowest point
	// to 4096 over its highest. Buried geometry then neither counts nor changes the framing.
	const auto terrain = world::Terrain::build(lo, worldId);
	const std::string w = lower(a.world);
	const fs::path theirsDir = !a.compare.empty() ? a.compare : a.instance / "mods" / "DynDOLOD Output" / "meshes" / "terrain" / w / "objects";
	const fs::path oursDir = !a.ours.empty() ? a.ours : a.instance / "mods" / "lodlite - Output" / "meshes" / "terrain" / w / "objects";
	std::map<std::pair<int, int>, std::array<fs::path, 2>> chunks;  // (x, y) -> theirs, ours
	for (int side = 0; side < 2; ++side)
		for (const auto& [c, path] : lod::objectChunkFiles(side ? oursDir : theirsDir, a.world))
			if (c.level == a.level && (!a.hasXY || (c.x == a.x && c.y == a.y)))
				chunks[{c.x, c.y}][side] = path;
	std::vector<lod::ExportRef> exportRefs;
	{
		const fs::path ex = a.instance / "Tools" / "DynDOLOD" / "Edit Scripts" / "Export" / ("LODGen_SSE_Export_" + a.world + ".txt");
		std::error_code ec;
		if (fs::exists(ex, ec))
			exportRefs = lod::readLodGenExport(ex);
	}
	const int li = lod::lodLevelIndex(a.level);
	auto load = [&](const fs::path& p) {
		std::vector<nif::Mesh> out;
		if (p.empty())
			return out;
		auto m = nif::readMeshes(readFile(p));
		if (m)
			for (auto& s : *m)
				// Without trees: no alpha-tested (passthru) shapes on either side. DynDOLOD's 3D tree
				// LOD shares its object atlas, so texture paths cannot tell trees apart.
				if (a.withTrees || (!lod::isTreeShape(s) && !s.name.starts_with("objpassthru")))
					out.push_back(std::move(s));
		return out;
	};

	// Each side's own mod folder first: its textures are there even when the mod is disabled
	// (or is a test build outside the instance).
	const fs::path roots[2]{theirsDir.parent_path().parent_path().parent_path().parent_path(),
		oursDir.parent_path().parent_path().parent_path().parent_path()};
	auto gpu = render::Gpu::create();
	render::ViewBaker baker(*gpu, [&](const std::string& p) -> std::optional<std::vector<uint8_t>> {
		for (auto& root : roots) {
			if (auto b = readBytes(pathBelow(root, p)))
				return b;
		}
		return assets.read(p);
	});
	struct Row {
		int x = 0, y = 0;
		double score = 0, lumTheirs = 0, lumOurs = 0;
		size_t covered = 0, onlyTheirs = 0, onlyOurs = 0, darker = 0, brighter = 0;
		std::string theirsOnlyRefs;
	};
	std::vector<Row> rows;
	std::multimap<double, std::pair<std::string, render::Image>> worst;  // score -> file name, composite (a.top worst kept)
	const auto t0 = std::chrono::steady_clock::now();
	for (auto& [xy, files] : chunks) {
		const auto corner = lod::chunkCorner(xy.first, xy.second);
		auto z = terrain.heightRange(xy.first, xy.second, a.level);
		if (z)
			*z = {(*z)[0] - 512.0f, (*z)[1] + 4096.0f};
		const auto c = lod::compareChunk(baker, load(files[0]), load(files[1]), corner, a.level, a.size ? a.size : 768, z);
		Row r{xy.first, xy.second, c.score};
		for (auto& v : c.views)
			r.covered += v.covered, r.onlyTheirs += v.onlyTheirs, r.onlyOurs += v.onlyOurs, r.darker += v.darker, r.brighter += v.brighter,
				r.lumTheirs += v.lumTheirs / double(c.views.size()), r.lumOurs += v.lumOurs / double(c.views.size());
		if (!c.views.empty()) {
			// Their refs under the top view's red regions: what we fail to draw.
			std::map<std::string, size_t> hits;
			for (auto& b : lod::diffRegions(c.views[0], lod::PixelDiff::OnlyTheirs, 8, 0.4f))
				for (auto& e : exportRefs)
					if (!e.lod[li].empty() && e.pos[0] >= b[0] && e.pos[0] < b[2] && e.pos[1] >= b[1] && e.pos[1] < b[3])
						++hits[e.editorId + " " + e.lod[li]];
			std::vector<std::pair<size_t, std::string>> byCount;
			for (auto& [k, n] : hits)
				byCount.push_back({n, k});
			std::sort(byCount.rbegin(), byCount.rend());
			for (size_t i = 0; i < byCount.size() && i < 8; ++i)
				r.theirsOnlyRefs += (i ? "; " : "") + byCount[i].second;
			if (a.top > 0 && (int(worst.size()) < a.top || c.score > worst.begin()->first)) {
				worst.emplace(c.score, std::pair{std::format("{}.{}.{}.{}.png", w, a.level, r.x, r.y), lod::composite(c)});
				if (int(worst.size()) > a.top)
					worst.erase(worst.begin());
			}
		}
		rows.push_back(std::move(r));
	}
	std::sort(rows.begin(), rows.end(), [](const Row& p, const Row& q) { return p.score > q.score; });
	std::println("{} level {}: {} chunks compared in {:.1f} s ({})", a.world, a.level, rows.size(),
		secondsSince(t0), a.withTrees ? "with trees" : "trees excluded");
	for (auto& t : baker.missingTextures())
		std::println("  missing texture {}", t);

	fs::create_directories(a.out);
	for (auto& [s, img] : worst)
		render::savePng(img.second, a.out / img.first);
	const fs::path report = !a.report.empty() ? a.report : a.out / std::format("lodcompare_{}_{}.tsv", w, a.level);
	auto tsv = createFile(report);
	tsv << "x\ty\tscore\tcovered\tonly theirs\tonly ours\tdarker\tbrighter\tlum theirs\tlum ours\ttheir refs where only they draw\n";
	for (size_t i = 0; i < rows.size(); ++i) {
		auto& r = rows[i];
		tsv << std::format("{}\t{}\t{:.3f}\t{}\t{}\t{}\t{}\t{}\t{:.3f}\t{:.3f}\t{}\n", r.x, r.y, r.score, r.covered, r.onlyTheirs, r.onlyOurs, r.darker,
			r.brighter, r.lumTheirs, r.lumOurs, r.theirsOnlyRefs);
		if (int(i) < a.top)
			std::println("  {:4},{:4} score {:.3f}  only theirs {:6}  only ours {:6}  darker {:6}  brighter {:6}  lum {:.2f}/{:.2f}{}", r.x, r.y, r.score,
				r.onlyTheirs, r.onlyOurs, r.darker, r.brighter, r.lumTheirs, r.lumOurs, r.theirsOnlyRefs.empty() ? "" : "\n        missing: " + r.theirsOnlyRefs);
	}
	finishFile(tsv, report);
	std::println("report {}", report.string());
	return 0;
}

}
