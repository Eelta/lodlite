#include "Cli.h"
#include "WorldInputs.h"

#include "ObjectChunk.h"
#include "OracleDiff.h"
#include "esp/LoadOrder.h"

#include <cmath>
#include <map>
#include <ostream>
#include <print>
#include <ranges>
#include <set>
#include <tuple>

namespace lodlite::cli {

int oracle(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	const fs::path exportFile = !a.compare.empty() ? a.compare
		: a.instance / "Tools" / "DynDOLOD" / "Edit Scripts" / "Export" / ("LODGen_SSE_Export_" + a.world + ".txt");
	const auto theirs = lod::readLodGenExport(exportFile);
	WorldAssets wa(*in, a);
	auto& assets = wa.assets;
	lod::MeshCache meshes(assets);
	const auto res = lod::diffAgainstExport(in->model, in->worldId, theirs, a.levels, &wa.lodModels, assets, meshes);

	std::println("{}: {} export refs, {:.1f} s", a.world, res.exportRefs, res.seconds);
	printLodFitPicks(wa.lodModels);
	for (int level : a.levels) {
		std::print("  level {:2}:", level);
		for (auto& [k, n] : res.counts)
			if (k.first == level)
				std::print("  {} {}", lod::diffKindName(k.second), n);
		std::println("");
	}

	// Differences grouped by (level, kind, our reason, our model, their model); biggest first.
	struct Group {
		size_t refs = 0;
		const lod::DiffRow* first = nullptr;
		std::set<std::string> bases;
	};
	auto ourModel = [](const lod::DiffRow& r) { return r.ours ? lod::oraclePath(r.ours->model) : std::string(); };
	auto ourWhy = [](const lod::DiffRow& r) { return r.ours ? outcomeName(r.ours->kind) : "-"; };
	std::map<std::tuple<int, lod::DiffKind, std::string, std::string, std::string>, Group> groups;
	for (auto& r : res.rows) {
		auto& g = groups[{r.level, r.kind, ourWhy(r), ourModel(r), r.theirModel}];
		if (!g.refs++)
			g.first = &r;
		g.bases.insert(r.ours && r.ours->base ? r.ours->base->editorId : r.theirs ? r.theirs->editorId : "");
	}
	std::vector<std::pair<const decltype(groups)::key_type*, const Group*>> order;
	for (auto& [k, g] : groups)
		order.push_back({&k, &g});
	std::ranges::stable_sort(order, std::greater<>{}, [](auto& p) { return p.second->refs; });
	std::println("\nLargest differences:");
	for (size_t i = 0; i < order.size() && i < 60; ++i) {
		auto& [k, g] = order[i];
		const auto& [level, kind, why, ours, their] = *k;
		const auto& r = *g->first;
		std::string bases;
		for (auto& b : g->bases) {
			if (bases.size() > 60) { bases += ", ..."; break; }
			bases += (bases.empty() ? "" : ", ") + b;
		}
		const auto pos = r.ours ? r.ours->ref->pos : r.theirs->pos;
		std::println("{:5} refs  L{:<2} {} (ours: {})  [{}]  e.g. {:08X} at {:.0f},{:.0f}", g->refs, level, lod::diffKindName(kind), why, bases, r.id, pos[0], pos[1]);
		if (!ours.empty()) std::println("        ours   {}", ours);
		if (!their.empty()) std::println("        theirs {}", their);
	}

	if (!a.report.empty()) {
		auto f = createFile(a.report);
		std::println(f, "level\tdiff\tFormID\tworld\tplugin\tbase\tcx\tcy\tx\ty\tz\tours\tour model\ttheir model\tfull model");
		for (auto& r : res.rows) {
			const auto pos = r.ours ? r.ours->ref->pos : r.theirs->pos;
			const int cx = static_cast<int>(std::floor(pos[0] / 4096)), cy = static_cast<int>(std::floor(pos[1] / 4096));
			std::println(f, "{}\t{}\t{:08X}\t{}\t{}\t{}\t{}\t{}\t{:.0f}\t{:.0f}\t{:.0f}\t{}\t{}\t{}\t{}", r.level, lod::diffKindName(r.kind), r.id,
				r.ours ? r.ours->world->editorId : "", r.ours ? in->lo.entry(r.ours->ref->plugin).plugin.name() : "",
				r.ours && r.ours->base ? r.ours->base->editorId : r.theirs ? r.theirs->editorId : "", cx, cy, pos[0], pos[1], pos[2],
				ourWhy(r), ourModel(r), r.theirModel, r.ours && r.ours->base ? r.ours->base->model : r.theirs ? r.theirs->full : "");
		}
		finishFile(f, a.report);
		std::println("report {}", a.report.string());
	}
	return 0;
}

}
