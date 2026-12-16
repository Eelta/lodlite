#include "LodAudit.h"
#include "util/Parallel.h"
#include "util/Time.h"

#include "ModelBounds.h"
#include "ModelShapes.h"
#include "Nif.h"
#include "PointIndex.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace lodlite::lod {

namespace {
	using P = std::array<float, 3>;

	// About 'target' points spread evenly over the triangles (by area), plus every vertex up to
	// 'target' more, so thin or small parts are not missed.
	std::vector<P> surfaceSamples(const std::vector<nif::Mesh>& meshes, size_t target)
	{
		double area = 0;
		auto triArea = [](const P& a, const P& b, const P& c) {
			const P u{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			return 0.5 * std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]);
		};
		size_t vertices = 0;
		for (auto& m : meshes) {
			vertices += m.positions.size();
			for (auto& t : m.triangles)
				if (t[0] < m.positions.size() && t[1] < m.positions.size() && t[2] < m.positions.size())
					area += triArea(m.positions[t[0]], m.positions[t[1]], m.positions[t[2]]);
		}
		std::vector<P> out;
		out.reserve(target * 2 + 16);
		const size_t vstep = std::max<size_t>(1, vertices / std::max<size_t>(1, target));
		size_t vi = 0;
		for (auto& m : meshes)
			for (auto& p : m.positions)
				if (vi++ % vstep == 0)
					out.push_back(p);
		if (area <= 0)
			return out;
		const double perArea = double(target) / area;
		double carry = 0;
		uint32_t seq = 0;
		auto halton = [](uint32_t i, uint32_t b) {
			double f = 1, r = 0;
			for (; i; i /= b) {
				f /= b;
				r += f * (i % b);
			}
			return r;
		};
		for (auto& m : meshes)
			for (auto& t : m.triangles) {
				if (t[0] >= m.positions.size() || t[1] >= m.positions.size() || t[2] >= m.positions.size())
					continue;
				const P &a = m.positions[t[0]], &b = m.positions[t[1]], &c = m.positions[t[2]];
				carry += triArea(a, b, c) * perArea;
				for (; carry >= 1.0; carry -= 1.0) {
					double r1 = halton(++seq, 2), r2 = halton(seq, 3);
					if (r1 + r2 > 1) {
						r1 = 1 - r1;
						r2 = 1 - r2;
					}
					const double r0 = 1 - r1 - r2;
					out.push_back({float(r0 * a[0] + r1 * b[0] + r2 * c[0]), float(r0 * a[1] + r1 * b[1] + r2 * c[1]), float(r0 * a[2] + r1 * b[2] + r2 * c[2])});
				}
			}
		return out;
	}

	constexpr size_t kSamples = 6000;
	constexpr size_t kFitSamples = 500;

	std::string meshesKey(const std::string& path)
	{
		std::string k = vfs::normalizePath(path);
		return k.starts_with("meshes\\") ? k : "meshes\\" + k;
	}

	std::vector<P> lifted(const std::vector<P>& pts, float dz)
	{
		std::vector<P> out = pts;
		for (auto& p : out)
			p[2] += dz;
		return out;
	}

	// A full model, read and sampled once for all the LOD models it is checked against.
	struct FullModel {
		std::vector<nif::Mesh> meshes;
		ModelBox bounds;
		std::vector<P> samples;
	};

	std::optional<FullModel> readFull(const std::string& path, const vfs::AssetSource& assets)
	{
		auto bytes = assets.read(meshesKey(path));
		if (!bytes)
			return std::nullopt;
		auto read = nif::readMeshes(*bytes);
		if (!read)
			return std::nullopt;
		FullModel f;
		keepSolidShapes(*read);
		f.meshes = std::move(*read);
		f.bounds = boxOf(f.meshes);
		f.samples = surfaceSamples(f.meshes, kSamples);
		return f;
	}

	// Fills c's measures against full; c.lod must be set.
	void measure(ModelCheck& c, const FullModel& full, MeshCache& lodMeshes, const AuditConfig& cfg)
	{
		c.fullRead = true;
		c.solid = !full.meshes.empty();
		c.fullSize = full.bounds.diagonal();
		if (!c.solid || c.lod.empty())
			return;
		const auto* lodM = lodMeshes.get(c.lod);
		if (!lodM || lodM->empty())
			return;
		c.lodRead = true;
		const ModelBox lb = boxOf(*lodM);
		c.lodSize = lb.diagonal();
		c.tolerance = fitTolerance(c.fullSize, c.lodSize);
		const auto lodPts = surfaceSamples(*lodM, kSamples);

		// Vertical offset: the one that puts most of the LOD surface on the full model.
		const PointIndex fullIdx(full.samples, c.tolerance);
		const float step = c.tolerance * 0.5f;
		double best = fullIdx.matched(lodPts, c.tolerance, kFitSamples);
		for (float dz = step; dz <= cfg.maxLift && best < 0.999; dz += step)
			for (float s : {-dz, dz}) {
				const double m = fullIdx.matched(lifted(lodPts, s), c.tolerance, kFitSamples);
				if (m > best + 0.02) {
					best = m;
					c.lift = -s;
				}
			}
		const auto fitted = lifted(lodPts, -c.lift);
		ModelBox fb2;
		for (auto& p : fitted)
			fb2.add(p);
		c.boundsOverlap = boxOverlap(full.bounds, fb2, c.tolerance);
		c.lodCovered = float(fullIdx.matched(fitted, c.tolerance, kSamples * 2));
		c.fullCovered = float(PointIndex(fitted, c.tolerance).matched(full.samples, c.tolerance, kSamples * 2));
	}

	// Verdict for a ref of the pair (size: full model size x ref scale).
	AuditKind verdict(const ModelCheck& c, float size, const AuditConfig& cfg)
	{
		if (!c.fullRead)
			return AuditKind::FullUnreadable;
		if (!c.solid)
			return AuditKind::NotSolid;
		if (c.lod.empty())
			return size < cfg.minVisibleSize ? AuditKind::Small : AuditKind::NoLodModel;
		if (!c.lodRead)
			return AuditKind::LodUnreadable;
		if (c.lodCovered < cfg.minLodCovered)
			return AuditKind::Mismatch;
		if (c.fullCovered < cfg.minFullCovered)
			return c.lodCovered >= cfg.onModel ? AuditKind::Partial : AuditKind::Mismatch;
		return AuditKind::Ok;
	}
}

const char* auditKindName(AuditKind k)
{
	switch (k) {
	case AuditKind::Ok: return "ok";
	case AuditKind::Mismatch: return "LOD model does not match the full model";
	case AuditKind::Partial: return "LOD model covers only part of the full model";
	case AuditKind::NoLodModel: return "visible, no LOD model";
	case AuditKind::LodUnreadable: return "LOD model missing or unreadable";
	case AuditKind::FullUnreadable: return "full model missing or unreadable";
	case AuditKind::Small: return "small, no LOD model";
	case AuditKind::NotSolid: return "no solid shapes (effects, water, sky, markers)";
	}
	return "?";
}

AuditResult auditWorld(const world::WorldModel& model, uint32_t worldId, const LodModelIndex* lodModels,
	const vfs::AssetSource& assets, MeshCache& lodMeshes, const AuditConfig& cfg)
{
	const auto t0 = std::chrono::steady_clock::now();
	AuditResult res;
	const auto wit = model.worlds.find(worldId);
	if (wit == model.worlds.end())
		return res;
	const world::Worldspace* world = &wit->second;
	const auto merged = mergedChildren(model, worldId);
	const auto refs = worldRefs(world, merged);
	const ParentTwins twins(model, world, refs);
	const int levelIdx = lodLevelIndex(cfg.level);

	// One check per (full model, LOD model); refs point at theirs.
	std::unordered_map<std::string, ModelCheck*> byKey;
	struct Pending {
		AuditRef ref;
		ModelCheck* check;
	};
	std::vector<Pending> pending;
	for (auto& [id, r, w] : refs) {
		auto b = model.bases.find(r->base);
		if (b == model.bases.end() || !objectLodCandidate(b->second.kind) || b->second.kind == world::BaseKind::Tree)
			continue;
		const auto& base = b->second;
		if (base.model.empty() || !r->alwaysPresent() || (w != world && twins.contains(r)))
			continue;
		auto choice = chooseLodModel(base, levelIdx, lodModels, assets);
		const std::string lodPath = choice ? meshesKey(choice->path) : std::string();
		const std::string key = meshesKey(base.model) + "|" + lodPath;
		auto& slot = byKey[key];
		if (!slot) {
			res.checks.push_back(std::make_unique<ModelCheck>());
			slot = res.checks.back().get();
			slot->full = base.model;
			slot->lod = lodPath;
			slot->source = choice ? choice->source : "";
		}
		pending.push_back({AuditRef{id, r, &base, w}, slot});
	}

	// Full models are read once each and not kept (all of them would not fit in memory).
	std::unordered_map<std::string, std::vector<ModelCheck*>> byFull;
	for (auto& c : res.checks)
		byFull[meshesKey(c->full)].push_back(c.get());
	std::vector<std::pair<const std::string, std::vector<ModelCheck*>>*> jobs;
	for (auto& e : byFull)
		jobs.push_back(&e);
	res.fullModels = jobs.size();
	parallelFor(jobs.size(), 0, [&](size_t i) {
		auto* job = jobs[i];
		const auto full = readFull(job->first, assets);
		if (!full)
			return;
		for (ModelCheck* c : job->second)
			measure(*c, *full, lodMeshes, cfg);
	});

	for (auto& [ref, c] : pending) {
		ref.check = c;
		ref.size = c->fullSize * ref.ref->scale;
		ref.kind = verdict(*c, ref.size, cfg);
		++res.counts[ref.kind];
		res.refs.push_back(ref);
	}
	res.seconds = secondsSince(t0);
	return res;
}

AuditKind checkPair(ModelCheck& c, const vfs::AssetSource& assets, MeshCache& lodMeshes, const AuditConfig& cfg)
{
	c.lod = c.lod.empty() ? c.lod : meshesKey(c.lod);
	if (const auto full = readFull(c.full, assets))
		measure(c, *full, lodMeshes, cfg);
	return verdict(c, std::numeric_limits<float>::max(), cfg);
}

}
