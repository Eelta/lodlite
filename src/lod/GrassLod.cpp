#include "GrassLod.h"

#include "Nif.h"
#include "esp/Format.h"
#include "esp/Plugin.h"
#include "util/Files.h"
#include "util/Hash.h"
#include "util/Parallel.h"
#include "util/Text.h"
#include "util/Time.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <meshoptimizer.h>
#include <numeric>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lodlite::lod {

namespace fs = std::filesystem;

namespace {

	// Bump whenever the grass LOD simplification or output layout changes.
	constexpr uint32_t kGrassLodVersion = 1;
	constexpr std::string_view kManifestHeader = "lodlite grasslod 1";

	fs::path manifestPath(const fs::path& outDir) { return outDir / "lodlite" / "grasslod.manifest"; }

	std::string hex64(uint64_t v) { return std::format("{:016x}", v); }

	bool parseHex64(std::string_view s, uint64_t& out)
	{
		if (s.empty() || s.size() > 16)
			return false;
		uint64_t v = 0;
		for (char c : s) {
			uint64_t d = 0;
			if (c >= '0' && c <= '9') d = static_cast<uint64_t>(c - '0');
			else if (c >= 'a' && c <= 'f') d = static_cast<uint64_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') d = static_cast<uint64_t>(c - 'A' + 10);
			else return false;
			v = (v << 4) | d;
		}
		out = v;
		return true;
	}

	uint64_t hashPluginFiles(const std::vector<std::pair<std::string, fs::path>>& pluginFiles)
	{
		Fnv h;
		h.add(pluginFiles.size());
		for (const auto& [name, path] : pluginFiles) {
			h.str(lower(name));
			std::error_code ec;
			const fs::path lp = winLongPath(path);
			const auto sz = fs::file_size(lp, ec);
			h.add(ec ? uint64_t{0} : static_cast<uint64_t>(sz));
			ec.clear();
			const auto wt = fs::last_write_time(lp, ec);
			h.add(ec ? int64_t{0} : static_cast<int64_t>(wt.time_since_epoch().count()));
		}
		return h.h;
	}

	std::string normalizeModelPath(std::string_view raw)
	{
		std::string p = lowerPath(raw);
		while (!p.empty() && (p.front() == '\\' || p.front() == ' '))
			p.erase(p.begin());
		while (!p.empty() && p.back() == ' ')
			p.pop_back();
		if (p.empty())
			return {};
		if (p.rfind("data\\", 0) == 0)
			p.erase(0, 5);
		if (p.rfind("meshes\\", 0) != 0)
			p.insert(0, "meshes\\");
		return p;
	}

	// Lowercase filename stem without directory or extension (matches CS GrassMeshLibrary::StemOf).
	std::string stemOf(std::string_view path)
	{
		const size_t slash = path.find_last_of("\\/");
		std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
		const size_t dot = name.rfind('.');
		if (dot != std::string_view::npos)
			name = name.substr(0, dot);
		return lower(name);
	}

	bool safeStem(std::string_view stem)
	{
		if (stem.empty())
			return false;
		for (unsigned char c : stem) {
			if (c < 32 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
				return false;
		}
		return stem != "." && stem != "..";
	}

	struct ManifestEntry {
		std::string stem;
		std::string srcPath;
		uint64_t srcStamp = 0;
		uint64_t ship0Stamp = 0;
		uint64_t ship1Stamp = 0;
		bool wrote0 = false;
		bool wrote1 = false;
	};

	struct Manifest {
		uint32_t version = 0;
		uint64_t pluginsHash = 0;
		std::unordered_map<std::string, ManifestEntry> entries;  // keyed by stem
		std::vector<std::string> outputs;                        // Data-relative paths written by lodlite
		bool valid = false;
	};

	Manifest readManifest(const fs::path& outDir)
	{
		Manifest m;
		const std::string text = readText(manifestPath(outDir));
		if (text.empty())
			return m;
		std::istringstream in(text);
		std::string line;
		if (!std::getline(in, line))
			return m;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line != kManifestHeader)
			return m;

		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty())
				continue;
			if (line.rfind("ver ", 0) == 0) {
				m.version = static_cast<uint32_t>(std::strtoul(line.c_str() + 4, nullptr, 10));
			} else if (line.rfind("plugins ", 0) == 0) {
				parseHex64(std::string_view(line).substr(8), m.pluginsHash);
			} else if (line.rfind("out\t", 0) == 0) {
				m.outputs.push_back(line.substr(4));
			} else if (line.rfind("entry\t", 0) == 0) {
				// entry\t<stem>\t<srcPath>\t<srcStamp>\t<ship0>\t<ship1>\t<wrote0>\t<wrote1>
				std::vector<std::string> cols;
				size_t p = 6;
				while (p <= line.size()) {
					const size_t q = line.find('\t', p);
					cols.push_back(q == std::string::npos ? line.substr(p) : line.substr(p, q - p));
					if (q == std::string::npos)
						break;
					p = q + 1;
				}
				if (cols.size() == 7) {
					ManifestEntry e;
					e.stem = cols[0];
					e.srcPath = cols[1];
					if (parseHex64(cols[2], e.srcStamp) && parseHex64(cols[3], e.ship0Stamp) && parseHex64(cols[4], e.ship1Stamp)) {
						e.wrote0 = cols[5] == "1";
						e.wrote1 = cols[6] == "1";
						m.entries[e.stem] = std::move(e);
					}
				}
			}
		}
		m.valid = (m.version == kGrassLodVersion);
		return m;
	}

	void writeManifest(const fs::path& outDir, uint64_t pluginsHash, const std::vector<ManifestEntry>& entries, const std::vector<std::string>& outputs)
	{
		std::string out;
		out.reserve(entries.size() * 128 + outputs.size() * 64 + 128);
		out += kManifestHeader;
		out += '\n';
		out += std::format("ver {}\n", kGrassLodVersion);
		out += std::format("plugins {}\n", hex64(pluginsHash));
		for (const auto& rel : outputs)
			out += std::format("out\t{}\n", rel);
		for (const auto& e : entries)
			out += std::format("entry\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n",
				e.stem, e.srcPath, hex64(e.srcStamp), hex64(e.ship0Stamp), hex64(e.ship1Stamp), e.wrote0 ? 1 : 0, e.wrote1 ? 1 : 0);
		replaceFile(manifestPath(outDir), std::span<const char>(out.data(), out.size()));
	}

	// Fast up-to-date check when plugin stamps did not change: verifies tracked NIF & shipped LOD stamps
	// and checks that every recorded output file still exists on disk.
	bool manifestIsUpToDate(const Manifest& m, uint64_t pluginsHash, const vfs::AssetSource& assets, const fs::path& outDir)
	{
		if (!m.valid || m.pluginsHash != pluginsHash)
			return false;
		for (const auto& [stem, e] : m.entries) {
			if (assets.stamp(e.srcPath) != e.srcStamp)
				return false;
			const std::string lod0Rel = "meshes\\lod\\grass\\" + stem + "_lod0.nif";
			const std::string lod1Rel = "meshes\\lod\\grass\\" + stem + "_lod1.nif";
			if (assets.stamp(lod0Rel) != e.ship0Stamp || assets.stamp(lod1Rel) != e.ship1Stamp)
				return false;
		}
		std::error_code ec;
		for (const auto& rel : m.outputs) {
			if (!fs::is_regular_file(winLongPath(outDir / u8path(rel)), ec))
				return false;
		}
		return true;
	}

	struct ActiveGrassModel {
		std::string stem;
		std::string srcPath;
	};

	struct PluginGrasRecord {
		std::string ownerPlugin;  // lowercase defining plugin name
		uint32_t localId = 0;
		bool deleted = false;
		std::string model;
	};

	// Walks only the top-level GRAS group of every active plugin in parallel, resolves winning
	// overrides in load order, and returns the unique active grass models (skipping stem collisions).
	std::vector<ActiveGrassModel> collectActiveGrassModels(
		const std::vector<std::pair<std::string, fs::path>>& pluginFiles,
		const vfs::AssetSource& assets, size_t& outCollisions)
	{
		using namespace esp;
		outCollisions = 0;
		const size_t n = pluginFiles.size();
		std::vector<uint8_t> isLight(n, 0);
		std::vector<std::vector<PluginGrasRecord>> perPlugin(n);

		// First pass in parallel: open each plugin, read light flag and walk GRAS top group only.
		// Master light-ness is resolved after all headers are read, so store raw formId + master name.
		struct RawRec {
			uint32_t formId = 0;
			bool deleted = false;
			std::string masterName;  // empty -> self
			std::string model;
		};
		std::vector<std::vector<RawRec>> rawPerPlugin(n);
		std::vector<std::string> lowerNames(n);
		for (size_t i = 0; i < n; ++i)
			lowerNames[i] = lower(pluginFiles[i].first);

		parallelFor(n, 0, [&](size_t i) {
			auto p = Plugin::open(pluginFiles[i].second, pluginFiles[i].first);
			if (!p)
				return;
			isLight[i] = p->isLight() ? 1 : 0;
			auto& dst = rawPerPlugin[i];
			const auto& masters = p->masters();
			p->walk([](Sig s) { return s == sig("GRAS"); }, [&](const RecordView& r, const WalkContext&) {
				if (r.type != sig("GRAS"))
					return;
				RawRec rec;
				rec.formId = r.formId;
				rec.deleted = (r.flags & RecFlag::Deleted) != 0;
				const uint8_t mi = static_cast<uint8_t>(r.formId >> 24);
				if (mi < masters.size())
					rec.masterName = lower(masters[mi]);
				if (!rec.deleted) {
					const auto data = r.data();
					if (!data.empty()) {
						forEachField(data, [&](Sig f, std::span<const uint8_t> fd) {
							if (f == sig("MODL"))
								rec.model = normalizeModelPath(zstr(fd));
						});
					}
				}
				dst.push_back(std::move(rec));
			});
		});

		std::unordered_map<std::string, bool> lightByName;
		lightByName.reserve(n * 2);
		for (size_t i = 0; i < n; ++i)
			lightByName[lowerNames[i]] = isLight[i] != 0;

		// Merge in load order to find winning GRAS record per canonical FormKey.
		std::unordered_map<uint64_t, std::string> winningModel;
		for (size_t i = 0; i < n; ++i) {
			for (const auto& rec : rawPerPlugin[i]) {
				const std::string& owner = rec.masterName.empty() ? lowerNames[i] : rec.masterName;
				auto lit = lightByName.find(owner);
				const bool ownerLight = lit != lightByName.end() && lit->second;
				const uint32_t local = ownerLight ? (rec.formId & 0xFFFu) : (rec.formId & 0xFFFFFFu);
				Fnv k;
				k.str(owner).add(local);
				if (rec.deleted)
					winningModel.erase(k.h);
				else if (!rec.model.empty())
					winningModel[k.h] = rec.model;
			}
		}

		// Group unique model paths by lowercase stem (GrassMeshLibrary keys strictly by stem).
		std::unordered_map<std::string, std::vector<std::string>> byStem;
		for (const auto& [fk, path] : winningModel) {
			const std::string stem = stemOf(path);
			if (!safeStem(stem))
				continue;
			auto& list = byStem[stem];
			if (std::find(list.begin(), list.end(), path) == list.end())
				list.push_back(path);
		}

		std::vector<ActiveGrassModel> result;
		result.reserve(byStem.size());
		for (auto& [stem, paths] : byStem) {
			if (paths.size() == 1) {
				result.push_back({stem, std::move(paths[0])});
				continue;
			}
			// Multiple distinct paths share one stem. Check whether they are byte-identical (or only one exists).
			std::vector<std::string> existing;
			for (const auto& p : paths)
				if (assets.stamp(p) != 0)
					existing.push_back(p);
			if (existing.empty())
				continue;
			if (existing.size() == 1) {
				result.push_back({stem, std::move(existing[0])});
				continue;
			}
			const auto firstBytes = assets.read(existing[0]);
			bool allSame = firstBytes.has_value();
			for (size_t i = 1; allSame && i < existing.size(); ++i) {
				const auto b = assets.read(existing[i]);
				if (!b || *b != *firstBytes)
					allSame = false;
			}
			if (allSame) {
				result.push_back({stem, std::move(existing[0])});
			} else {
				++outCollisions;
				std::println("grass LOD: skipping colliding stem '{}' ({} distinct NIFs, e.g. {} vs {})",
					stem, existing.size(), existing[0], existing[1]);
			}
		}

		std::sort(result.begin(), result.end(), [](const ActiveGrassModel& a, const ActiveGrassModel& b) {
			return a.stem < b.stem;
		});
		return result;
	}

	// Compacts a GrassMesh to only the vertices referenced by `tris`, optimizing vertex cache/fetch.
	nif::GrassMesh compactGrassMesh(const nif::GrassMesh& src, const std::vector<std::array<uint32_t, 3>>& tris)
	{
		nif::GrassMesh dst;
		dst.name = src.name;
		dst.material = src.material;
		dst.clampMode = src.clampMode;
		dst.fullPrecision = src.fullPrecision;
		dst.hasNormals = src.hasNormals;
		dst.hasTangents = src.hasTangents;
		dst.hasColors = src.hasColors;

		std::vector<uint32_t> remap(src.positions.size(), std::numeric_limits<uint32_t>::max());
		dst.triangles.reserve(tris.size());
		for (const auto& t : tris) {
			if (t[0] == t[1] || t[1] == t[2] || t[2] == t[0])
				continue;
			std::array<uint32_t, 3> nt{};
			for (int k = 0; k < 3; ++k) {
				uint32_t& r = remap[t[k]];
				if (r == std::numeric_limits<uint32_t>::max()) {
					r = static_cast<uint32_t>(dst.positions.size());
					dst.positions.push_back(src.positions[t[k]]);
					dst.uvs.push_back(src.uvs[t[k]]);
					if (src.hasNormals && t[k] < src.normals.size())
						dst.normals.push_back(src.normals[t[k]]);
					if (src.hasColors && t[k] < src.colors.size())
						dst.colors.push_back(src.colors[t[k]]);
				}
				nt[k] = r;
			}
			dst.triangles.push_back(nt);
		}
		if (!dst.triangles.empty() && !dst.positions.empty()) {
			std::vector<unsigned> idx(dst.triangles.size() * 3);
			for (size_t i = 0; i < dst.triangles.size(); ++i) {
				idx[i * 3 + 0] = dst.triangles[i][0];
				idx[i * 3 + 1] = dst.triangles[i][1];
				idx[i * 3 + 2] = dst.triangles[i][2];
			}
			meshopt_optimizeVertexCache(idx.data(), idx.data(), idx.size(), dst.positions.size());
			for (size_t i = 0; i < dst.triangles.size(); ++i)
				dst.triangles[i] = {idx[i * 3 + 0], idx[i * 3 + 1], idx[i * 3 + 2]};
		}
		return dst;
	}

	float triangleArea(const std::array<float, 3>& a, const std::array<float, 3>& b, const std::array<float, 3>& c) noexcept
	{
		const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
		const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
		const float cx = aby * acz - abz * acy;
		const float cy = abz * acx - abx * acz;
		const float cz = abx * acy - aby * acx;
		return 0.5f * std::sqrt(cx * cx + cy * cy + cz * cz);
	}

	// Stage 1: attribute-aware meshoptimizer simplification preserving UVs, vertex normals, and wind alpha.
	nif::GrassMesh simplifyGrassStage1(const nif::GrassMesh& src, size_t targetTris, float targetError, bool permissive)
	{
		const size_t nv = src.positions.size();
		const size_t nt = src.triangles.size();
		if (nv < 3 || nt <= targetTris)
			return src;

		std::vector<unsigned> indices(nt * 3);
		for (size_t i = 0; i < nt; ++i) {
			indices[i * 3 + 0] = src.triangles[i][0];
			indices[i * 3 + 1] = src.triangles[i][1];
			indices[i * 3 + 2] = src.triangles[i][2];
		}

		// Pack 6 attributes per vertex: [u, v, nx, ny, nz, windAlpha].
		constexpr size_t kAttrCount = 6;
		std::vector<float> attrs(nv * kAttrCount, 0.0f);
		for (size_t i = 0; i < nv; ++i) {
			float* a = &attrs[i * kAttrCount];
			a[0] = src.uvs[i][0];
			a[1] = src.uvs[i][1];
			if (src.hasNormals && i < src.normals.size()) {
				a[2] = src.normals[i][0];
				a[3] = src.normals[i][1];
				a[4] = src.normals[i][2];
			} else {
				a[4] = 1.0f;
			}
			if (src.hasColors && i < src.colors.size())
				a[5] = src.colors[i][3];
		}
		constexpr float kWeights[kAttrCount] = {1.5f, 1.5f, 0.35f, 0.35f, 0.35f, 0.25f};

		// Lock the 3 vertices of the triangle containing the tallest vertex (preserving exact
		// canopyHeight for CS Grass Lighting) and one lowest ground-contact vertex so Stage 1
		// never lifts a grass clump off the ground.
		std::vector<unsigned char> locks(nv, 0);
		size_t tallest = 0, lowest = 0;
		for (size_t i = 1; i < nv; ++i) {
			if (src.positions[i][2] > src.positions[tallest][2])
				tallest = i;
			if (src.positions[i][2] < src.positions[lowest][2])
				lowest = i;
		}
		locks[tallest] = 1;
		locks[lowest] = 1;
		for (const auto& t : src.triangles) {
			if (t[0] == tallest || t[1] == tallest || t[2] == tallest) {
				locks[t[0]] = locks[t[1]] = locks[t[2]] = 1;
				break;
			}
		}
		for (const auto& t : src.triangles) {
			if (t[0] == lowest || t[1] == lowest || t[2] == lowest) {
				locks[t[0]] = locks[t[1]] = locks[t[2]] = 1;
				break;
			}
		}

		std::vector<unsigned> outIdx(indices.size());
		const unsigned opts = permissive ? meshopt_SimplifyPermissive : 0u;
		const size_t outCount = meshopt_simplifyWithAttributes(
			outIdx.data(), indices.data(), indices.size(),
			src.positions.front().data(), nv, sizeof(float) * 3,
			attrs.data(), sizeof(float) * kAttrCount, kWeights, kAttrCount,
			locks.data(), targetTris * 3, targetError, opts, nullptr);

		if (outCount < 3 || outCount >= indices.size())
			return src;

		std::vector<std::array<uint32_t, 3>> outTris;
		outTris.reserve(outCount / 3);
		for (size_t i = 0; i + 2 < outCount; i += 3)
			outTris.push_back({outIdx[i], outIdx[i + 1], outIdx[i + 2]});
		auto compacted = compactGrassMesh(src, outTris);
		return compacted.triangles.empty() ? src : compacted;
	}

	// Stage 2: spatially-stratified connected-component pruning with exact canopy-height preservation
	// and conservative horizontal width compensation (leaves Z, normals, UVs, and wind alpha untouched).
	nif::GrassMesh pruneGrassComponents(const nif::GrassMesh& mesh, size_t targetTris, float maxWiden)
	{
		const size_t nv = mesh.positions.size();
		const size_t nt = mesh.triangles.size();
		if (nt <= targetTris || nv < 3)
			return mesh;

		// Disjoint-set over vertices: union triangle vertices AND coincident positions (0.1 u grid)
		// so front/back double-sided faces or UV-seam-split halves of one blade stay atomic.
		std::vector<uint32_t> parent(nv);
		std::iota(parent.begin(), parent.end(), 0u);
		auto findRoot = [&](uint32_t x) {
			while (parent[x] != x) {
				parent[x] = parent[parent[x]];
				x = parent[x];
			}
			return x;
		};
		auto unite = [&](uint32_t a, uint32_t b) {
			a = findRoot(a);
			b = findRoot(b);
			if (a != b)
				parent[b] = a;
		};

		for (const auto& t : mesh.triangles) {
			unite(t[0], t[1]);
			unite(t[1], t[2]);
		}

		// Quantized positional welding for DSU grouping only (never alters actual vertex data).
		std::unordered_map<uint64_t, uint32_t> posCell;
		posCell.reserve(nv * 2);
		for (uint32_t i = 0; i < nv; ++i) {
			const auto& p = mesh.positions[i];
			const int64_t qx = static_cast<int64_t>(std::llround(p[0] * 10.0f));
			const int64_t qy = static_cast<int64_t>(std::llround(p[1] * 10.0f));
			const int64_t qz = static_cast<int64_t>(std::llround(p[2] * 10.0f));
			Fnv k;
			k.add(qx).add(qy).add(qz);
			auto [it, inserted] = posCell.emplace(k.h, i);
			if (!inserted)
				unite(it->second, i);
		}

		struct Comp {
			std::vector<uint32_t> triIndices;
			float area = 0.0f;
			double sumX = 0.0, sumY = 0.0, sumZ = 0.0, sumW = 0.0;
			float cx = 0.0f, cy = 0.0f, cz = 0.0f;
			float minZ = std::numeric_limits<float>::infinity();
			float maxZ = -std::numeric_limits<float>::infinity();
		};
		std::unordered_map<uint32_t, size_t> compByRoot;
		std::vector<Comp> comps;

		float meshMinZ = std::numeric_limits<float>::infinity();
		float meshMaxZ = -std::numeric_limits<float>::infinity();
		float meshMaxRadiusXY = 0.0f;
		float totalArea = 0.0f;

		for (const auto& p : mesh.positions) {
			meshMinZ = std::min(meshMinZ, p[2]);
			meshMaxZ = std::max(meshMaxZ, p[2]);
			meshMaxRadiusXY = std::max(meshMaxRadiusXY, std::hypot(p[0], p[1]));
		}

		for (uint32_t ti = 0; ti < nt; ++ti) {
			const auto& t = mesh.triangles[ti];
			const uint32_t r = findRoot(t[0]);
			auto [it, inserted] = compByRoot.emplace(r, comps.size());
			if (inserted)
				comps.emplace_back();
			Comp& c = comps[it->second];
			c.triIndices.push_back(ti);
			const auto& p0 = mesh.positions[t[0]];
			const auto& p1 = mesh.positions[t[1]];
			const auto& p2 = mesh.positions[t[2]];
			const float a = triangleArea(p0, p1, p2);
			c.area += a;
			totalArea += a;
			const float w = std::max(a, 1e-4f);
			c.sumX += w * (p0[0] + p1[0] + p2[0]) / 3.0;
			c.sumY += w * (p0[1] + p1[1] + p2[1]) / 3.0;
			c.sumZ += w * (p0[2] + p1[2] + p2[2]) / 3.0;
			c.sumW += w;
			c.minZ = std::min({c.minZ, p0[2], p1[2], p2[2]});
			c.maxZ = std::max({c.maxZ, p0[2], p1[2], p2[2]});
		}

		if (comps.size() <= 2)
			return mesh;

		for (auto& c : comps) {
			if (c.sumW > 0.0) {
				c.cx = static_cast<float>(c.sumX / c.sumW);
				c.cy = static_cast<float>(c.sumY / c.sumW);
				c.cz = static_cast<float>(c.sumZ / c.sumW);
			}
		}

		const float groundBand = meshMinZ + std::max(2.0f, (meshMaxZ - meshMinZ) * 0.15f);
		std::vector<float> importance(comps.size(), 0.0f);
		size_t tallestIdx = 0;
		size_t groundIdx = 0;
		for (size_t i = 0; i < comps.size(); ++i) {
			// Ground-touching blades get a slight boost so layered grasses keep a rooted base
			// rather than floating upper cards.
			const float groundBoost = comps[i].minZ <= groundBand ? 1.15f : 1.0f;
			importance[i] = std::sqrt(std::max(comps[i].area, 1e-3f)) * groundBoost;
			if (comps[i].maxZ > comps[tallestIdx].maxZ ||
				(comps[i].maxZ == comps[tallestIdx].maxZ && comps[i].area > comps[tallestIdx].area))
				tallestIdx = i;
			if (comps[i].minZ < comps[groundIdx].minZ ||
				(comps[i].minZ == comps[groundIdx].minZ && comps[i].area > comps[groundIdx].area))
				groundIdx = i;
		}

		// 3D farthest-point sampling seeded by both the tallest canopy component (exact canopyHeight)
		// and the lowest grounded component (never lifts a clump off the ground).
		std::vector<uint8_t> picked(comps.size(), 0);
		std::vector<size_t> chosen;
		chosen.reserve(comps.size());
		std::vector<float> minDist2(comps.size(), std::numeric_limits<float>::infinity());

		auto selectComp = [&](size_t idx) {
			picked[idx] = 1;
			chosen.push_back(idx);
			const float px = comps[idx].cx, py = comps[idx].cy, pz = comps[idx].cz;
			for (size_t j = 0; j < comps.size(); ++j) {
				if (picked[j])
					continue;
				const float dx = comps[j].cx - px, dy = comps[j].cy - py, dz = comps[j].cz - pz;
				const float d2 = dx * dx + dy * dy + dz * dz;
				if (d2 < minDist2[j])
					minDist2[j] = d2;
			}
		};

		selectComp(tallestIdx);
		size_t chosenTris = comps[tallestIdx].triIndices.size();
		if (groundIdx != tallestIdx && chosenTris + comps[groundIdx].triIndices.size() <= targetTris + std::max<size_t>(4, targetTris / 4)) {
			selectComp(groundIdx);
			chosenTris += comps[groundIdx].triIndices.size();
		}

		while (chosenTris < targetTris) {
			size_t best = comps.size();
			float bestScore = -1.0f;
			for (size_t i = 0; i < comps.size(); ++i) {
				if (picked[i])
					continue;
				const size_t ct = comps[i].triIndices.size();
				// Avoid wildly overshooting targetTris once we already have at least 2 components.
				if (chosen.size() >= 2 && chosenTris + ct > targetTris + std::max<size_t>(4, targetTris / 4))
					continue;
				const float d = std::sqrt(minDist2[i]) + 1.0f;
				const float score = d * importance[i];
				if (score > bestScore) {
					bestScore = score;
					best = i;
				}
			}
			if (best == comps.size())
				break;
			selectComp(best);
			chosenTris += comps[best].triIndices.size();
		}

		if (chosen.size() == comps.size())
			return mesh;

		float keptArea = 0.0f;
		std::vector<std::array<uint32_t, 3>> keptTris;
		keptTris.reserve(chosenTris);
		std::vector<int32_t> vertComp(nv, -1);
		for (size_t ci : chosen) {
			keptArea += comps[ci].area;
			for (uint32_t ti : comps[ci].triIndices) {
				const auto& t = mesh.triangles[ti];
				keptTris.push_back(t);
				vertComp[t[0]] = static_cast<int32_t>(ci);
				vertComp[t[1]] = static_cast<int32_t>(ci);
				vertComp[t[2]] = static_cast<int32_t>(ci);
			}
		}

		nif::GrassMesh widened = mesh;
		if (maxWiden > 1.0f && keptArea > 1e-4f && totalArea > keptArea * 1.15f) {
			const float widen = std::clamp(std::pow(totalArea / keptArea, 0.30f), 1.0f, maxWiden);
			const float maxAllowedR = meshMaxRadiusXY * 1.05f;
			for (size_t vi = 0; vi < nv; ++vi) {
				const int32_t ci = vertComp[vi];
				if (ci < 0)
					continue;
				const float cx = comps[static_cast<size_t>(ci)].cx;
				const float cy = comps[static_cast<size_t>(ci)].cy;
				float nx = cx + (widened.positions[vi][0] - cx) * widen;
				float ny = cy + (widened.positions[vi][1] - cy) * widen;
				const float r = std::hypot(nx, ny);
				if (maxAllowedR > 1e-3f && r > maxAllowedR) {
					const float s = maxAllowedR / r;
					nx *= s;
					ny *= s;
				}
				widened.positions[vi][0] = nx;
				widened.positions[vi][1] = ny;
			}
		}

		return compactGrassMesh(widened, keptTris);
	}

	// Builds one LOD tier for a source grass mesh. Returns nullopt if the mesh doesn't shrink enough.
	std::optional<nif::GrassMesh> buildGrassTier(const nif::GrassMesh& src, bool farTier, size_t maxAllowedTris)
	{
		const size_t srcTris = src.triangles.size();
		const size_t minSource = farTier ? 16 : 24;
		if (srcTris < minSource)
			return std::nullopt;

		const size_t target = farTier
			? std::clamp(static_cast<size_t>(std::lround(srcTris * 0.18)), size_t{6}, size_t{36})
			: std::clamp(static_cast<size_t>(std::lround(srcTris * 0.45)), size_t{12}, size_t{128});

		const float stage1Error = farTier ? 0.15f : 0.06f;
		nif::GrassMesh m = simplifyGrassStage1(src, target, stage1Error, farTier);
		if (m.triangles.size() > target)
			m = pruneGrassComponents(m, target, farTier ? 1.35f : 1.20f);

		const size_t minKeep = farTier ? 3 : 4;
		if (m.triangles.size() < minKeep || m.triangles.size() > maxAllowedTris)
			return std::nullopt;
		return m;
	}

	void removeEmptyGrassDir(const fs::path& outDir)
	{
		std::error_code ec;
		const fs::path dir = winLongPath(outDir / "meshes" / "LOD" / "Grass");
		if (fs::is_directory(dir, ec) && fs::is_empty(dir, ec))
			fs::remove(dir, ec);
	}

}

bool detectGrassOptimizations(const vfs::AssetSource& assets)
{
	return assets.stamp("shaders\\features\\grassoptimizations.ini") != 0 ||
		assets.stamp("shaders\\grassoptimizations\\grasscullingcs.hlsl") != 0;
}

size_t removeGrassLod(const fs::path& outDir)
{
	const fs::path mp = manifestPath(outDir);
	const std::string text = readText(mp);
	if (text.empty())
		return 0;

	size_t removed = 0;
	std::istringstream in(text);
	std::string line;
	std::error_code ec;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.rfind("out\t", 0) == 0) {
			const std::string rel = line.substr(4);
			if (!rel.empty() && fs::remove(winLongPath(outDir / u8path(rel)), ec))
				++removed;
		}
	}
	fs::remove(winLongPath(mp), ec);
	removeEmptyGrassDir(outDir);
	return removed;
}

GrassLodStats buildGrassLod(const std::vector<std::pair<std::string, fs::path>>& pluginFiles,
	const vfs::AssetSource& assets, const fs::path& outDir, bool force, bool forceEvenIfUndetected)
{
	const auto t0 = std::chrono::steady_clock::now();
	GrassLodStats stats;
	stats.detected = detectGrassOptimizations(assets);
	if (!stats.detected && !forceEvenIfUndetected) {
		stats.removed = removeGrassLod(outDir);
		stats.seconds = secondsSince(t0);
		return stats;
	}

	const uint64_t pluginsHash = hashPluginFiles(pluginFiles);
	const Manifest prev = readManifest(outDir);
	if (!force && manifestIsUpToDate(prev, pluginsHash, assets, outDir)) {
		stats.upToDate = true;
		stats.totalModels = prev.entries.size();
		for (const auto& [stem, e] : prev.entries) {
			if (e.wrote0) ++stats.keptLod0;
			if (e.wrote1) ++stats.keptLod1;
			if (e.ship0Stamp) ++stats.shippedLod0;
			if (e.ship1Stamp) ++stats.shippedLod1;
		}
		stats.seconds = secondsSince(t0);
		return stats;
	}

	const auto models = collectActiveGrassModels(pluginFiles, assets, stats.skippedCollision);
	stats.totalModels = models.size();

	struct WorkItem {
		ActiveGrassModel model;
		uint64_t srcStamp = 0;
		uint64_t ship0Stamp = 0;
		uint64_t ship1Stamp = 0;
		bool reusePrev = false;
		bool prevWrote0 = false;
		bool prevWrote1 = false;
	};
	std::vector<WorkItem> items(models.size());
	for (size_t i = 0; i < models.size(); ++i) {
		auto& w = items[i];
		w.model = models[i];
		w.srcStamp = assets.stamp(w.model.srcPath);
		w.ship0Stamp = assets.stamp("meshes\\lod\\grass\\" + w.model.stem + "_lod0.nif");
		w.ship1Stamp = assets.stamp("meshes\\lod\\grass\\" + w.model.stem + "_lod1.nif");
		if (!force && prev.valid) {
			if (auto it = prev.entries.find(w.model.stem); it != prev.entries.end()) {
				const auto& pe = it->second;
				if (pe.srcPath == w.model.srcPath && pe.srcStamp == w.srcStamp &&
					pe.ship0Stamp == w.ship0Stamp && pe.ship1Stamp == w.ship1Stamp) {
					std::error_code ec;
					const bool ok0 = !pe.wrote0 || fs::is_regular_file(winLongPath(outDir / "meshes" / "LOD" / "Grass" / u8path(w.model.stem + "_LOD0.nif")), ec);
					const bool ok1 = !pe.wrote1 || fs::is_regular_file(winLongPath(outDir / "meshes" / "LOD" / "Grass" / u8path(w.model.stem + "_LOD1.nif")), ec);
					if (ok0 && ok1) {
						w.reusePrev = true;
						w.prevWrote0 = pe.wrote0;
						w.prevWrote1 = pe.wrote1;
					}
				}
			}
		}
	}

	struct ItemResult {
		ManifestEntry entry;
		bool built0 = false, built1 = false;
		bool kept0 = false, kept1 = false;
		bool shipped0 = false, shipped1 = false;
		bool small = false, missing = false, invalid = false;
		size_t srcTris = 0, lod0Tris = 0, lod1Tris = 0;
	};
	std::vector<ItemResult> results(items.size());

	const fs::path grassOutDir = outDir / "meshes" / "LOD" / "Grass";
	parallelFor(items.size(), 0, [&](size_t i) {
		const auto& w = items[i];
		auto& r = results[i];
		r.entry.stem = w.model.stem;
		r.entry.srcPath = w.model.srcPath;
		r.entry.srcStamp = w.srcStamp;
		r.entry.ship0Stamp = w.ship0Stamp;
		r.entry.ship1Stamp = w.ship1Stamp;
		r.shipped0 = w.ship0Stamp != 0;
		r.shipped1 = w.ship1Stamp != 0;

		if (w.reusePrev) {
			r.entry.wrote0 = w.prevWrote0;
			r.entry.wrote1 = w.prevWrote1;
			r.kept0 = w.prevWrote0;
			r.kept1 = w.prevWrote1;
			return;
		}

		if (r.shipped0 && r.shipped1)
			return;

		const auto bytes = assets.read(w.model.srcPath);
		if (!bytes) {
			r.missing = true;
			return;
		}
		const auto src = nif::readGrassMesh(*bytes);
		if (!src) {
			r.invalid = true;
			return;
		}

		const size_t st = src->triangles.size();
		if (st < 16) {
			r.small = true;
			return;
		}

		r.srcTris = st;
		size_t t0 = st;
		if (!r.shipped0) {
			const size_t maxLod0 = (st * 3) / 4;
			if (auto lod0 = buildGrassTier(*src, false, maxLod0)) {
				const auto outBytes = nif::writeGrassLodModel(*lod0);
				replaceFile(grassOutDir / u8path(w.model.stem + "_LOD0.nif"), outBytes);
				r.entry.wrote0 = true;
				r.built0 = true;
				t0 = lod0->triangles.size();
			}
		}
		r.lod0Tris = t0;

		size_t t1 = t0;
		if (!r.shipped1) {
			const size_t maxLod1 = r.entry.wrote0 ? std::min(st / 2, (t0 * 3) / 4) : (st / 2);
			if (auto lod1 = buildGrassTier(*src, true, maxLod1)) {
				const auto outBytes = nif::writeGrassLodModel(*lod1);
				replaceFile(grassOutDir / u8path(w.model.stem + "_LOD1.nif"), outBytes);
				r.entry.wrote1 = true;
				r.built1 = true;
				t1 = lod1->triangles.size();
			}
		}
		r.lod1Tris = t1;
		if (!r.entry.wrote0 && !r.entry.wrote1 && !r.shipped0 && !r.shipped1)
			r.small = true;
	});

	std::vector<ManifestEntry> newEntries;
	std::vector<std::string> newOutputs;
	std::unordered_set<std::string> newOutputSet;
	newEntries.reserve(results.size());

	for (auto& r : results) {
		if (r.built0) ++stats.builtLod0;
		if (r.built1) ++stats.builtLod1;
		if (r.kept0) ++stats.keptLod0;
		if (r.kept1) ++stats.keptLod1;
		if (r.shipped0) ++stats.shippedLod0;
		if (r.shipped1) ++stats.shippedLod1;
		if (r.small) ++stats.skippedSmall;
		if (r.missing) ++stats.skippedMissing;
		if (r.invalid) ++stats.skippedInvalid;
		if (r.built0 || r.built1) {
			stats.sourceTris += r.srcTris;
			stats.lod0Tris += r.lod0Tris;
			stats.lod1Tris += r.lod1Tris;
		}
		if (r.entry.wrote0) {
			const std::string rel = "meshes\\LOD\\Grass\\" + r.entry.stem + "_LOD0.nif";
			newOutputs.push_back(rel);
			newOutputSet.insert(lowerPath(rel));
		}
		if (r.entry.wrote1) {
			const std::string rel = "meshes\\LOD\\Grass\\" + r.entry.stem + "_LOD1.nif";
			newOutputs.push_back(rel);
			newOutputSet.insert(lowerPath(rel));
		}
		newEntries.push_back(std::move(r.entry));
	}

	// Remove any previously written grass LOD files that are no longer emitted (mod removed,
	// author shipped their own LOD, stem collision appeared, etc.).
	std::error_code ec;
	for (const auto& oldRel : prev.outputs) {
		if (!newOutputSet.contains(lowerPath(oldRel))) {
			if (fs::remove(winLongPath(outDir / u8path(oldRel)), ec))
				++stats.removed;
		}
	}

	writeManifest(outDir, pluginsHash, newEntries, newOutputs);
	removeEmptyGrassDir(outDir);
	stats.seconds = secondsSince(t0);
	return stats;
}

}
