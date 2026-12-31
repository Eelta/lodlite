#include "TerrainLod.h"

#include "ImageIo.h"
#include "TerrainMaterial.h"
#include "util/Files.h"
#include "util/Hash.h"
#include "util/Parallel.h"
#include "util/Time.h"
#include "vfs/AssetSource.h"
#include "world/Terrain.h"
#include "world/TerrainLayers.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace lodlite::lod {

namespace fs = std::filesystem;

namespace {

	// Bump when the tile mesh, its file or the bake gives something else for the same inputs.
	constexpr uint32_t kTerrainLodVersion = 3;  // 3: water-only tiles + explicit-cell water rule + WATER cull allpass

	struct Node {
		int level, x, y;
	};
	using NodeId = std::tuple<int, int, int>;  // level, x, y
	using Keys = std::map<NodeId, uint64_t>;

	TerrainBakeConfig bakeConfig(const TerrainLodConfig& cfg, const LodSettings& tree, int level)
	{
		TerrainBakeConfig b = cfg.bake;
		if (level > tree.minLevel) {
			if (cfg.scaleCoarse) {
				uint32_t size = cfg.bake.size;
				for (int l = tree.minLevel; l < level && size > 32; l *= 2)
					size /= 2;
				b.size = std::max(32u, size);
			} else {
				b.size = cfg.coarseSize;
			}
		}
		return b;
	}

	std::string keysPath(std::string_view world, SeasonId season = SeasonId::Default)
	{
		return std::format("lodlite\\{}{}.terrain", vfs::normalizePath(world), seasonFileSuffix(season));
	}

	constexpr std::string_view kKeysHeader = "lodlite terrain 1";

	// The header, then "level x y key" per line (key 0: being built, so never current).
	Keys loadKeys(const fs::path& out, std::string_view world, SeasonId season = SeasonId::Default)
	{
		Keys keys;
		std::ifstream in(pathBelow(out, keysPath(world, season)));
		if (std::string header; !std::getline(in, header) || header != kKeysHeader)
			return keys;
		int l = 0, x = 0, y = 0;
		uint64_t k = 0;
		while (in >> std::dec >> l >> x >> y >> std::hex >> k)
			keys[{l, x, y}] = k;
		return keys;
	}

	void writeKeys(const fs::path& out, std::string_view world, const Keys& keys, SeasonId season = SeasonId::Default)
	{
		std::string text = std::format("{}\n", kKeysHeader);
		for (const auto& [id, k] : keys)
			text += std::format("{} {} {} {:016x}\n", std::get<0>(id), std::get<1>(id), std::get<2>(id), k);
		replaceFile(pathBelow(out, keysPath(world, season)), text);
	}

	// The mesh first: what the game reads, so a check finds a half-written node by it too.
	std::array<std::string, 3> nodeFiles(std::string_view world, const NodeId& n, SeasonId season = SeasonId::Default)
	{
		const auto [l, x, y] = n;
		return {terrainTilePath(world, l, x, y, season), terrainTexturePath(world, l, x, y, false, season), terrainTexturePath(world, l, x, y, true, season)};
	}

	bool present(const fs::path& out, const std::array<std::string, 3>& files)
	{
		std::error_code ec;
		return std::ranges::all_of(files, [&](const std::string& f) { return fs::exists(pathBelow(out, f), ec); });
	}

	size_t remove(const fs::path& out, const std::array<std::string, 3>& files)
	{
		std::error_code ec;
		size_t n = 0;
		for (const auto& f : files)
			n += fs::remove(pathBelow(out, f), ec) ? 1 : 0;
		return n;
	}

	uint64_t materialKey(const TerrainMaterial& m, const vfs::AssetSource& assets)
	{
		Fnv h;
		for (const std::string* p : {&m.diffuse, &m.normal, &m.ao})
			h.str(*p).add(p->empty() ? uint64_t{0} : assets.stamp(*p));
		return h.add(m.pbr).h;
	}

	// The tree's nodes over the cells with LAND or water, coarse levels last.
	std::vector<Node> landNodes(const world::Terrain& terrain, const LodSettings& tree)
	{
		std::vector<Node> nodes;
		const auto& b = terrain.cellBounds();
		if (b[0] > b[2])
			return nodes;
		for (int l = tree.minLevel; l <= tree.maxLevel; l *= 2) {
			const auto first = tree.chunkOf({b[0], b[1]}, l);
			for (int y = first[1]; y <= b[3]; y += l)
				for (int x = first[0]; x <= b[2]; x += l)
					if (tree.covers({x, y}) && (terrain.hasLand(x, y, l) || terrain.hasWater(x, y, l)))
						nodes.push_back({l, x, y});
		}
		return nodes;
	}

	// Per node: its inputs, as the header lists them.
	class NodeKeys {
	public:
		NodeKeys(const TerrainLodInputs& in, const TerrainLodConfig& cfg, const TerrainMaterial& fallback) : in_(in), cfg_(cfg)
		{
			Fnv h;
			h.add(terrainLodKey(cfg)).str(vfs::normalizePath(in.world)).add(in.tree.minLevel).add(in.tree.maxLevel);
			h.add(in.terrain.defaultHeight().value_or(0.0f)).add(in.terrain.defaultHeight().has_value());
			shared_ = h.add(materialKey(fallback, in.assets)).h;
			// Each landscape texture once (after seasonal LTEX swap): its files and their stamps.
			for (const auto& [k, c] : in.layers.cells())
				for (const auto& q : c.quadrants) {
					add(mapLtex(q.base), fallback);
					for (const auto& a : q.alpha)
						add(mapLtex(a.texture), fallback);
				}
		}

		uint64_t operator()(const Node& n) const
		{
			Fnv h;
			h.add(shared_).add(n.level).add(n.x).add(n.y);
			// Heights and water of the node and of the ring of cells the slope reads past its edge.
			const int ring = (terrainBakeMargin(n.level, bakeConfig(cfg_, in_.tree, n.level)) + world::Terrain::kGrid - 2) / (world::Terrain::kGrid - 1);
			for (int y = n.y - ring; y < n.y + n.level + ring; ++y)
				for (int x = n.x - ring; x < n.x + n.level + ring; ++x)
					h.add(in_.terrain.cellHash(x, y));
			std::vector<std::array<int, 3>> installed;  // level, x, y
			for (int y = n.y; y < n.y + n.level; ++y)
				for (int x = n.x; x < n.x + n.level; ++x) {
					if (const auto* c = in_.layers.cell(x, y)) {
						for (const auto& q : c->quadrants) {
							const uint32_t qb = mapLtex(q.base);
							h.add(qb).add(materials_.at(qb));
							for (const auto& a : q.alpha) {
								const uint32_t at = mapLtex(a.texture);
								h.add(at).add(materials_.at(at)).add(a.order).add(a.opacity);
							}
						}
						h.add(c->colors.size()).bytes(c->colors.data(), c->colors.size());
					} else if (!in_.terrain.hasLand(x, y)) {
						// The installed tiles the bake may take this cell from (TerrainBake: finest level first).
						for (int l = in_.tree.minLevel; l <= in_.tree.maxLevel; l *= 2) {
							const auto t = in_.tree.chunkOf({x, y}, l);
							installed.push_back({l, t[0], t[1]});
						}
					}
				}
			std::ranges::sort(installed);
			installed.erase(std::ranges::unique(installed).begin(), installed.end());
			for (const auto& [l, x, y] : installed) {
				uint64_t sd = 0, sn = 0;
				if (in_.season != SeasonId::Default) {
					sd = in_.assets.stamp(terrainTexturePath(in_.world, l, x, y, false, in_.season));
					if (sd)
						sn = in_.assets.stamp(terrainTexturePath(in_.world, l, x, y, true, in_.season));
				}
				if (!sd) {
					sd = in_.assets.stamp(terrainTexturePath(in_.world, l, x, y));
					sn = in_.assets.stamp(terrainTexturePath(in_.world, l, x, y, true));
				}
				h.add(sd).add(sn);
			}
			return h.h;
		}

	private:
		uint32_t mapLtex(uint32_t id) const
		{
			if (!id || !in_.ltexSwaps || in_.ltexSwaps->empty())
				return id;
			const auto it = in_.ltexSwaps->find(id);
			return it == in_.ltexSwaps->end() ? id : it->second;
		}

		void add(uint32_t id, const TerrainMaterial& fallback)
		{
			if (!materials_.contains(id))
				materials_[id] = materialKey(resolveTerrainMaterial(in_.model, in_.assets, id, fallback).material, in_.assets);
		}

		const TerrainLodInputs& in_;
		const TerrainLodConfig& cfg_;
		uint64_t shared_ = 0;
		std::unordered_map<uint32_t, uint64_t> materials_;  // LTEX (0: default) -> materialKey
	};

}

uint64_t terrainLodKey(const TerrainLodConfig& cfg)
{
	Fnv h;
	h.add(kTerrainLodVersion).add(MESHOPTIMIZER_VERSION).add(kTerrainErrorPerLevel);
	h.add(cfg.mesh.resolution).add(cfg.mesh.skirtDepth).add(cfg.mesh.maxError.value_or(-1.0f));
	const auto& b = cfg.bake;
	h.add(b.size).add(cfg.coarseSize).add(b.repeatsPerCell).add(b.vertexColorStrength).add(b.normalStrength).add(b.pbrGamma).add(b.pbrScale).add(b.occlusionStrength);
	// High-resolution options extend the key only when enabled: the default configuration keeps
	// the exact legacy key, so existing terrain-only outputs stay current until a setting changes.
	if (cfg.scaleCoarse)
		h.str("coarse-scale");
	if (cfg.normalBc5)
		h.str("normal-bc5");
	return h.str(cfg.defaultDiffuse).str(cfg.defaultNormal).h;
}

TerrainLodStats buildTerrainLod(const TerrainLodInputs& in, const fs::path& out, const TerrainLodConfig& cfg)
{
	const auto t0 = std::chrono::steady_clock::now();
	TerrainLodStats st;
	const auto fallback = defaultTerrainMaterial(in.assets, cfg.defaultDiffuse, cfg.defaultNormal);
	const auto nodes = landNodes(in.terrain, in.tree);
	const NodeKeys nodeKey(in, cfg, fallback);
	const Keys old = loadKeys(out, in.world, in.season);
	const Keys defaultKeys = in.season != SeasonId::Default ? loadKeys(out, in.world, SeasonId::Default) : Keys{};
	{
		// Listed before anything is written, so an interrupted run's new files are still found and
		// removed later.
		Keys pending = old;
		for (const Node& n : nodes)
			pending.try_emplace({n.level, n.x, n.y}, 0);
		if (pending.size() != old.size())
			writeKeys(out, in.world, pending, in.season);
	}

	std::optional<TerrainTextureCache> localTextures;
	TerrainTextureCache& textures = in.share ? in.share->textures : localTextures.emplace(in.assets);
	const TerrainBakeInputs bake{in.layers, in.terrain, in.model, in.assets, in.tree, in.world, fallback, textures, in.season, in.ltexSwaps};
	std::vector<uint64_t> keys(nodes.size());  // 0: nothing written (no LAND after all)
	std::vector<uint8_t> built(nodes.size());  // 0: unchanged, 1: baked, 2: copied from Default
	std::mutex statsMutex;
	auto getTile = [&](const Node& n) -> std::optional<TerrainTile> {
		const NodeId id{n.level, n.x, n.y};
		if (in.share) {
			std::lock_guard lock(in.share->tileMutex);
			if (const auto it = in.share->tiles.find(id); it != in.share->tiles.end())
				return it->second;
		}
		auto tile = buildTerrainTile(in.terrain, n.level, n.x, n.y, cfg.mesh);
		if (tile && in.share) {
			std::lock_guard lock(in.share->tileMutex);
			in.share->tiles.try_emplace(id, *tile);
		}
		return tile;
	};
	parallelFor(nodes.size(), cfg.threads, [&](size_t i) {
		const Node& n = nodes[i];
		const NodeId id{n.level, n.x, n.y};
		const auto files = nodeFiles(in.world, id, in.season);
		const uint64_t key = nodeKey(n);
		if (!cfg.force) {
			if (const auto it = old.find(id); it != old.end() && it->second == key && present(out, files)) {
				keys[i] = key;
				return;
			}
		}
		// Seasonal fast path: if this tile's LTEX inputs are identical to Default (e.g. already-snowy
		// regions in Winter, or unchanged regions in Spring/Summer/Autumn), copy Default's BC1 DDS
		// textures and only rewrite the .btr header paths without re-baking.
		if (in.season != SeasonId::Default) {
			if (const auto dit = defaultKeys.find(id); dit != defaultKeys.end() && dit->second == key) {
				const auto defFiles = nodeFiles(in.world, id, SeasonId::Default);
				if (present(out, defFiles)) {
					if (const auto tile = getTile(n)) {
						replaceFile(pathBelow(out, files[1]), readFile(pathBelow(out, defFiles[1])));
						replaceFile(pathBelow(out, files[2]), readFile(pathBelow(out, defFiles[2])));
						replaceFile(pathBelow(out, files[0]), writeTerrainTile(*tile, in.world, n.level, n.x, n.y, in.season));
						keys[i] = key;
						built[i] = 2;
						std::lock_guard lock(statsMutex);
						st.levels[n.level].vertices += tile->positions.size();
						return;
					}
				}
			}
		}
		const auto tile = getTile(n);
		TerrainBakeStats bs;
		const auto tex = tile ? bakeTerrainTextures(bake, n.level, n.x, n.y, bakeConfig(cfg, in.tree, n.level), &bs) : std::nullopt;
		if (!tex)
			return;
		const auto normalFormat = cfg.normalBc5 ? render::DdsFormat::BC5 : render::DdsFormat::BC1;
		replaceFile(pathBelow(out, files[1]), render::encodeDds(tex->diffuse, {.format = render::DdsFormat::BC1, .linearLightMips = true, .parallel = false}));
		replaceFile(pathBelow(out, files[2]), render::encodeDds(tex->normal, {.format = normalFormat, .parallel = false}));
		replaceFile(pathBelow(out, files[0]), writeTerrainTile(*tile, in.world, n.level, n.x, n.y, in.season));
		keys[i] = key;
		built[i] = 1;
		std::lock_guard lock(statsMutex);
		st.bake += bs;
		st.levels[n.level].vertices += tile->positions.size();
	});

	Keys now;
	for (size_t i = 0; i < nodes.size(); ++i) {
		const Node& n = nodes[i];
		auto& ls = st.levels[n.level];
		if (!keys[i])
			continue;
		++ls.nodes;
		if (built[i] == 1) ++ls.built;
		else if (built[i] == 2) ++ls.copied;
		else ++ls.unchanged;
		now[{n.level, n.x, n.y}] = keys[i];
	}
	for (const auto& [id, k] : old)
		if (!now.contains(id) && remove(out, nodeFiles(in.world, id, in.season)))
			++st.levels[std::get<0>(id)].removed;
	writeKeys(out, in.world, now, in.season);
	st.decodes = textures.decodes();
	st.unreadable = textures.unreadable();
	st.seconds = secondsSince(t0);
	return st;
}

size_t removeTerrainLod(const fs::path& out, std::string_view world, SeasonId season)
{
	size_t n = 0;
	for (const auto& [id, k] : loadKeys(out, world, season))
		n += remove(out, nodeFiles(world, id, season));
	std::error_code ec;
	return n + (fs::remove(pathBelow(out, keysPath(world, season)), ec) ? 1 : 0);
}

bool terrainLodPresent(const fs::path& out, std::string_view world, SeasonId season)
{
	for (const auto& [id, k] : loadKeys(out, world, season))
		if (!present(out, nodeFiles(world, id, season)))
			return false;
	return true;
}

}
