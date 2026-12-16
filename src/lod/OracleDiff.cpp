#include "OracleDiff.h"
#include "util/Parallel.h"
#include "util/Time.h"
#include "util/Text.h"

#include <chrono>
#include <fstream>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace lodlite::lod {

std::string oraclePath(std::string_view p)
{
	std::string s = lowerPath(p);
	if (s.starts_with("meshes\\"))
		s.erase(0, 7);
	return s;
}

std::vector<ExportRef> readLodGenExport(const std::filesystem::path& file)
{
	std::ifstream in(file);
	if (!in)
		throw std::runtime_error("cannot open " + file.string());
	std::vector<ExportRef> out;
	std::string line;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.find('=') != std::string::npos && line.find('\t') == std::string::npos)
			continue;  // header: GameMode=, Worldspace=, LimitCoords..
		std::vector<std::string_view> c;
		for (size_t p = 0; p <= line.size();) {
			const size_t q = std::min(line.find('\t', p), line.size());
			c.emplace_back(line.data() + p, q - p);
			p = q + 1;
		}
		// formid, flags, x, y, z, rx, ry, rz, scale, editor ID, record flags, options, full, lod4..lod32
		if (c.size() < 14)
			continue;
		ExportRef r;
		r.id = static_cast<uint32_t>(std::stoul(std::string(c[0]), nullptr, 16));
		for (int i = 0; i < 3; ++i)
			r.pos[i] = std::stof(std::string(c[2 + i]));
		r.editorId = c[9];
		r.large = c[11].find("LargeRef") != std::string_view::npos;
		r.full = oraclePath(c[12]);
		for (int l = 0; l < 4 && 13 + l < static_cast<int>(c.size()); ++l)
			r.lod[l] = oraclePath(c[13 + l]);
		out.push_back(std::move(r));
	}
	return out;
}

const char* diffKindName(DiffKind k)
{
	switch (k) {
	case DiffKind::Same: return "same";
	case DiffKind::OtherModel: return "other LOD model";
	case DiffKind::OnlyTheirs: return "only theirs";
	case DiffKind::OnlyOurs: return "only ours";
	case DiffKind::TreeBillboard: return "tree: our billboard, their model";
	case DiffKind::NotOurs: return "not a LOD ref of ours";
	}
	return "?";
}

OracleDiff diffAgainstExport(const world::WorldModel& model, uint32_t worldId, const std::vector<ExportRef>& theirs,
	const std::vector<int>& levels, const LodModelIndex* lodModels, const vfs::AssetSource& assets, MeshCache& meshes)
{
	const auto t0 = std::chrono::steady_clock::now();
	OracleDiff res;
	res.exportRefs = theirs.size();
	const auto* world = &model.worlds.at(worldId);
	const auto merged = mergedChildren(model, worldId);
	const auto refs = worldRefs(world, merged);
	const ParentTwins twins(model, world, refs);

	// Pairs: same FormID in the same place, else the export ref at the same place (within 16
	// units) with the same editor ID. FormIDs of ESL and late plugins differ between load orders.
	std::unordered_map<uint32_t, const ExportRef*> byId;
	std::unordered_multimap<int64_t, const ExportRef*> byPlace;
	auto placeKey = [](const std::array<float, 3>& p, int dx, int dy) {
		return (static_cast<int64_t>(std::floor(p[0] / 32)) + dx) * 1000003 + static_cast<int64_t>(std::floor(p[1] / 32)) + dy;
	};
	for (auto& t : theirs) {
		byId.emplace(t.id, &t);
		byPlace.emplace(placeKey(t.pos, 0, 0), &t);
	}
	auto near = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
		const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
		return dx * dx + dy * dy + dz * dz < 16.0f * 16.0f;
	};
	std::unordered_map<uint32_t, const ExportRef*> pair;  // our FormID -> theirs
	std::unordered_set<const ExportRef*> paired;
	for (auto& cr : refs) {
		const ExportRef* t = nullptr;
		if (auto it = byId.find(cr.id); it != byId.end() && near(it->second->pos, cr.ref->pos))
			t = it->second;
		else if (auto b = model.bases.find(cr.ref->base); b != model.bases.end())
			for (int dx = -1; dx <= 1 && !t; ++dx)
				for (int dy = -1; dy <= 1 && !t; ++dy) {
					auto [lo, hi] = byPlace.equal_range(placeKey(cr.ref->pos, dx, dy));
					for (auto e = lo; e != hi && !t; ++e)
						if (!paired.contains(e->second) && near(e->second->pos, cr.ref->pos) && iequals(e->second->editorId, b->second.editorId))
							t = e->second;
				}
		if (t && paired.insert(t).second)
			pair.emplace(cr.id, t);
	}

	for (int level : levels) {
		const int li = lodLevelIndex(level);
		ChunkRequest req;
		req.model = &model;
		req.world = world;
		req.merged = merged;
		req.lodModels = lodModels;
		req.assets = &assets;
		req.level = level;
		std::vector<std::optional<RefOutcome>> ours(refs.size());
		parallelFor(refs.size(), 0, [&](size_t i) { ours[i] = classifyRef(req, refs[i], twins, meshes); });

		std::unordered_map<uint32_t, size_t> ourIdx;
		auto add = [&](DiffKind k, uint32_t id, const ExportRef* t, std::optional<RefOutcome> o) {
			++res.counts[{level, k}];
			if (k != DiffKind::Same)
				res.rows.push_back({level, k, id, t, std::move(o), t ? t->lod[li] : std::string()});
		};
		using K = RefOutcome::Kind;
		for (size_t i = 0; i < refs.size(); ++i) {
			auto& o = ours[i];
			if (!o)
				continue;
			ourIdx.emplace(o->id, i);
			auto it = pair.find(o->id);
			const ExportRef* t = it == pair.end() ? nullptr : it->second;
			const std::string their = t ? t->lod[li] : std::string();
			const bool weDraw = o->kind == K::Built || o->kind == K::Tree;
			if (!weDraw)
				add(their.empty() ? DiffKind::Same : DiffKind::OnlyTheirs, o->id, t, o);
			else if (their.empty())
				add(DiffKind::OnlyOurs, o->id, t, o);
			else if (o->kind == K::Tree)
				add(DiffKind::TreeBillboard, o->id, t, o);
			else
				add(oraclePath(o->model) == their ? DiffKind::Same : DiffKind::OtherModel, o->id, t, o);
		}
		for (auto& t : theirs)
			if (!t.lod[li].empty() && !paired.contains(&t))
				add(DiffKind::NotOurs, t.id, &t, std::nullopt);
	}
	std::ranges::sort(res.rows, {}, [](const DiffRow& r) { return std::pair(r.level, r.id); });
	res.seconds = secondsSince(t0);
	return res;
}

}
