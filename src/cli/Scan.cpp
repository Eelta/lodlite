#include "Cli.h"
#include "WorldInputs.h"

#include <print>

namespace lodlite::cli {

int scan(const Args& a)
{
	const WorldInputs in(a);
	const auto& model = in.model;
	const auto& st = in.stats;
	const auto& problems = in.problems;

	std::println("profile {}: {} plugins, {} base records, {} REFR records, {} unresolved, {} listed large refs not large (non-master override), {:.1f} s",
		in.mo2.profile(), st.plugins, st.baseRecords, st.refRecords, st.unresolved, st.largeRefsOverridden, st.seconds);
	for (size_t i = 0; i < problems.size() && i < 15; ++i)
		std::println("  problem: {}", problems[i]);
	if (problems.size() > 15)
		std::println("  ... {} problems", problems.size());

	size_t lodStatics = 0, trees = 0;
	for (auto& [id, b] : model.bases) {
		lodStatics += b.kind == world::BaseKind::Static && b.hasLodModel();
		trees += b.kind == world::BaseKind::Tree;
	}
	std::println("bases: {} resolved, {} statics with LOD models, {} trees", model.bases.size(), lodStatics, trees);

	if (!hasWorld(in, a))
		return 1;
	const uint32_t wid = in.worldId;
	const auto* w = in.world;
	size_t deleted = 0, disabled = 0, withLod = 0, treeRefs = 0, missingBase = 0;
	for (auto& [id, r] : w->refs) {
		if (r.flags & esp::RecFlag::Deleted) { ++deleted; continue; }
		auto it = model.bases.find(r.base);
		if (it == model.bases.end()) { ++missingBase; continue; }
		const auto& b = it->second;
		const bool lod = b.kind == world::BaseKind::Static && b.hasLodModel();
		const bool tree = b.kind == world::BaseKind::Tree;
		if (!lod && !tree)
			continue;
		if (!r.alwaysPresent()) { ++disabled; continue; }
		withLod += lod;
		treeRefs += tree;
	}
	std::println("{} ({:08X}): {} refs, {} deleted, {} LAND records; LOD-relevant: {} statics, {} trees, {} initially disabled; {} refs to other base types (markers, sounds, items)",
		w->editorId, wid, w->refs.size(), deleted, w->landRecords, withLod, treeRefs, disabled, missingBase);
	return 0;
}

}
