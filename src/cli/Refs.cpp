#include "Cli.h"
#include "WorldInputs.h"
#include "util/Text.h"

#include "ObjectChunk.h"
#include "world/Terrain.h"

#include <map>
#include <print>
#include <ranges>

namespace lodlite::cli {

namespace {

	bool inArea(const Args& a, const world::Placement& r)
	{
		const auto c = r.cell();
		return c[0] >= a.x && c[0] < a.x + a.level && c[1] >= a.y && c[1] < a.y + a.level;
	}

	// Refs of the chunk area grouped by base type and model, or (--file, no area) every ref whose
	// model path contains the text, anywhere in the world.
	void grouped(const Args& a, const esp::LoadOrder& lo, const world::WorldModel& model, const world::Worldspace& w)
	{
		const std::string needle = lower(a.target);
		std::map<std::string, std::pair<size_t, std::string>> groups;  // "kind model" -> count, example
		for (auto& [id, r] : w.refs) {
			auto b = model.bases.find(r.base);
			const std::string m = lower(b == model.bases.end() ? "" : b->second.model);
			if (needle.empty() ? !inArea(a, r) : m.find(needle) == std::string::npos)
				continue;
			const std::string key = b == model.bases.end() ? std::format("(base {:08X} not modelled)", r.base) : std::format("{} {}", world::baseKindName(b->second.kind), m);
			auto& g = groups[key];
			if (!g.first++) {
				const auto c = r.cell();
				g.second = std::format("{:08X} {} cell {},{}", id, lo.entry(r.plugin).plugin.name(), c[0], c[1]);
			}
		}
		std::vector<std::pair<size_t, std::string>> sorted;
		for (auto& [k, g] : groups)
			sorted.emplace_back(g.first, std::format("{}  e.g. {}", k, g.second));
		std::ranges::sort(sorted, std::greater{});
		for (auto& [n, s] : sorted)
			std::println("{:6}  {}", n, s);
	}

	// --terrain 1: each object LOD candidate of the chunk area (--file: model path text filter)
	// with the terrain and water height under it.
	void withTerrain(const Args& a, const esp::LoadOrder& lo, const world::WorldModel& model, const world::Worldspace& w, uint32_t worldId)
	{
		const auto terrain = world::Terrain::build(lo, worldId);
		const std::string needle = lower(a.target);
		std::println("FormID\tplugin\tbase\tmodel\tx\ty\tz\tterrain\tz - terrain\twater");
		for (auto& [id, r] : w.refs) {
			if (!inArea(a, r))
				continue;
			auto b = model.bases.find(r.base);
			if (b == model.bases.end() || !lod::objectLodCandidate(b->second.kind))
				continue;
			const std::string m = lower(b->second.model);
			if (!needle.empty() && m.find(needle) == std::string::npos)
				continue;
			const auto h = terrain.height(r.pos[0], r.pos[1]);
			const auto wat = terrain.water(r.pos[0], r.pos[1]);
			std::println("{:08X}\t{}\t{}\t{}\t{:.0f}\t{:.0f}\t{:.0f}\t{}\t{}\t{}", id, lo.entry(r.plugin).plugin.name(), b->second.editorId, m, r.pos[0], r.pos[1],
				r.pos[2], h ? std::format("{:.0f}", *h) : "-", h ? std::format("{:.0f}", r.pos[2] - *h) : "-", wat ? std::format("{:.0f}", *wat) : "-");
		}
	}

}

int refs(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	if (a.terrain)
		withTerrain(a, in->lo, in->model, *in->world, in->worldId);
	else
		grouped(a, in->lo, in->model, *in->world);
	return 0;
}

}
