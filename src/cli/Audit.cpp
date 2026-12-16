#include "Cli.h"
#include "WorldInputs.h"

#include "ObjectChunk.h"
#include "LodAudit.h"

#include <map>
#include <ostream>
#include <print>
#include <set>

namespace lodlite::cli {

// Ground truth for object LOD: every ref static LOD should show, checked against its full
// model (lod/LodAudit.h). Prints the problems by model pair, biggest first.
int audit(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	WorldAssets wa(*in, a);
	auto& assets = wa.assets;
	lod::MeshCache meshes(assets);
	lod::AuditConfig cfg;
	cfg.level = a.level;
	if (a.size)
		cfg.minVisibleSize = static_cast<float>(a.size);
	if (!a.target.empty()) {  // one pair: --file <full model> --lod <LOD model>
		lod::ModelCheck c;
		c.full = a.target;
		c.lod = a.lod;
		const auto kind = lod::checkPair(c, assets, meshes, cfg);
		std::println("{}\n  full {} (size {:.0f})\n  LOD  {} (size {:.0f})\n  full covered {:.0f}%, LOD covered {:.0f}%, bounds {:.0f}%, lift {:.0f}, tol {:.0f}",
			lod::auditKindName(kind), c.full, c.fullSize, c.lod, c.lodSize, c.fullCovered * 100, c.lodCovered * 100, c.boundsOverlap * 100, c.lift, c.tolerance);
		return 0;
	}
	const auto res = lod::auditWorld(in->model, in->worldId, &wa.lodModels, assets, meshes, cfg);

	std::println("{} level {}: {} refs, {} full models, {} model pairs, {:.1f} s", a.world, cfg.level, res.refs.size(), res.fullModels, res.checks.size(), res.seconds);
	for (auto& [k, n] : res.counts)
		std::println("  {:7}  {}", n, lod::auditKindName(k));

	// Problems grouped by model pair; impact = refs x largest size.
	struct Group {
		lod::AuditKind kind;
		const lod::ModelCheck* check;
		size_t refs = 0;
		float maxSize = 0;
		const lod::AuditRef* largest = nullptr;
		std::set<std::string> bases;
	};
	std::map<std::pair<const lod::ModelCheck*, lod::AuditKind>, Group> groups;
	for (auto& r : res.refs) {
		if (r.kind == lod::AuditKind::Ok || r.kind == lod::AuditKind::Small || r.kind == lod::AuditKind::NotSolid)
			continue;
		auto& g = groups.try_emplace({r.check, r.kind}, Group{r.kind, r.check}).first->second;
		++g.refs;
		if (r.size >= g.maxSize) {
			g.maxSize = r.size;
			g.largest = &r;
		}
		g.bases.insert(r.base->editorId);
	}
	std::vector<const Group*> order;
	for (auto& [k, g] : groups)
		order.push_back(&g);
	std::ranges::sort(order, std::greater<>{}, [](const Group* g) { return g->refs * g->maxSize; });
	auto basesOf = [](const Group& g) {
		std::string s;
		for (auto& b : g.bases) {
			if (s.size() > 60) { s += ", ..."; break; }
			s += (s.empty() ? "" : ", ") + b;
		}
		return s;
	};
	auto where = [](const lod::AuditRef& r) {
		const auto c = r.ref->cell();
		return std::format("{:08X} {} cell {},{} at {:.0f},{:.0f},{:.0f}", r.id, r.world->editorId, c[0], c[1], r.ref->pos[0], r.ref->pos[1], r.ref->pos[2]);
	};
	std::println("\nTop problems (refs x largest size):");
	for (size_t i = 0; i < order.size() && i < 40; ++i) {
		const Group& g = *order[i];
		std::println("{:4} refs, up to {:5.0f} u  {}  [{}]", g.refs, g.maxSize, lod::auditKindName(g.kind), basesOf(g));
		std::println("      full {}", g.check->full);
		if (!g.check->lod.empty())
			std::println("      LOD  {} ({}): full covered {:.0f}%, LOD covered {:.0f}%, bounds {:.0f}%, tol {:.0f}", g.check->lod, g.check->source,
				g.check->fullCovered * 100, g.check->lodCovered * 100, g.check->boundsOverlap * 100, g.check->tolerance);
		if (g.check->lift != 0)
			std::println("      LOD raised {:.0f} u", g.check->lift);
		std::println("      e.g. {}", where(*g.largest));
	}

	if (!a.report.empty()) {
		auto f = createFile(a.report);
		std::println(f, "kind\trefs\tmax size\tfull covered\tLOD covered\tbounds overlap\tbases\tfull model\tLOD model\tfrom\tlargest ref");
		for (auto* g : order)
			std::println(f, "{}\t{}\t{:.0f}\t{:.2f}\t{:.2f}\t{:.2f}\t{}\t{}\t{}\t{}\t{}", lod::auditKindName(g->kind), g->refs, g->maxSize, g->check->fullCovered,
				g->check->lodCovered, g->check->boundsOverlap, basesOf(*g), g->check->full, g->check->lod, g->check->source, where(*g->largest));
		std::println(f, "\nFormID\tworld\tbase\tcx\tcy\tx\ty\tz\tsize\tkind\tfull covered\tLOD covered\tfull model\tLOD model");
		for (auto& r : res.refs) {
			if (r.kind == lod::AuditKind::Ok)
				continue;
			const auto c = r.ref->cell();
			std::println(f, "{:08X}\t{}\t{}\t{}\t{}\t{:.0f}\t{:.0f}\t{:.0f}\t{:.0f}\t{}\t{:.2f}\t{:.2f}\t{}\t{}", r.id, r.world->editorId, r.base->editorId, c[0], c[1],
				r.ref->pos[0], r.ref->pos[1], r.ref->pos[2], r.size, lod::auditKindName(r.kind), r.check->fullCovered, r.check->lodCovered, r.check->full, r.check->lod);
		}
		finishFile(f, a.report);
	}
	return 0;
}

}
