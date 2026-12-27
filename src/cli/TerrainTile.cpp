// terraintile: terrain LOD tile meshes built from the exact heights (lod/TerrainTile), measured
// against those heights next to the installed terrain LOD (.btr, e.g. xLODGen's).
#include "Cli.h"
#include "util/IntMath.h"
#include "WorldInputs.h"

#include "ImageIo.h"
#include "ImageOps.h"
#include "TerrainBake.h"
#include "TerrainMaterial.h"
#include "LodSettings.h"
#include "TerrainTile.h"
#include "util/Files.h"
#include "util/Parallel.h"
#include "util/Time.h"
#include "world/Terrain.h"
#include "world/TerrainLayers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <ostream>
#include <map>
#include <numbers>
#include <print>
#include <set>

namespace lodlite::cli {

namespace {
	const lod::TerrainWaterCell* findWater(const std::vector<lod::TerrainWaterCell>& cells, int x, int y)
	{
		const auto it = std::ranges::find_if(cells, [&](const lod::TerrainWaterCell& w) { return w.x == x && w.y == y; });
		return it == cells.end() ? nullptr : &*it;
	}

	// What the terrain LOD textures are baked from (6b): the LAND layers and the texture files
	// their LTEX are drawn with (lod/TerrainMaterial), found or missing.
	void printLayers(const world::TerrainLayers& layers, const world::Terrain& terrain, const world::WorldModel& model, const vfs::AssetSource& assets, const lod::TerrainMaterial& fallback)
	{
		size_t quadrants = 0, withBase = 0, alpha = 0, maxAlpha = 0, colors = 0;
		std::map<uint32_t, size_t> uses;  // LTEX -> layers drawing it (0: the default landscape texture)
		for (const auto& [k, c] : layers.cells()) {
			colors += !c.colors.empty();
			for (const auto& q : c.quadrants) {
				++quadrants;
				withBase += q.base != 0;
				++uses[q.base];
				alpha += q.alpha.size();
				maxAlpha = std::max(maxAlpha, q.alpha.size());
				for (const auto& l : q.alpha)
					++uses[l.texture];
			}
		}
		std::println("LAND layers: {} cells ({} with heights), {} quadrants, {} with a base texture, {} alpha layers (max {} in one quadrant), {} cells with vertex colours",
			layers.cells().size(), terrain.cells(), quadrants, withBase, alpha, maxAlpha, colors);
		std::println("  default landscape texture: {} (normal {}, {})", fallback.diffuse, fallback.normal.empty() ? "none" : fallback.normal, assets.stamp(fallback.diffuse) ? "installed" : "NOT installed");
		static constexpr std::array<std::string_view, 5> kWhy{"", "LTEX not loaded", "no texture set", "no diffuse in the texture set", "diffuse not installed"};
		size_t drawn = 0, pbr = 0, normals = 0, ao = 0;
		std::vector<std::string> missing;
		for (const auto& [id, n] : uses) {
			if (!id)
				continue;
			const auto r = lod::resolveTerrainMaterial(model, assets, id, fallback);
			if (r.missing != lod::TerrainMaterialMissing::None) {
				missing.push_back(std::format("{:08X}: {} ({} layers)", id, kWhy[size_t(r.missing)], n));
				continue;
			}
			++drawn;
			pbr += r.material.pbr;
			normals += !r.material.normal.empty();
			ao += !r.material.ao.empty();
		}
		std::println("  land textures: {} drawn ({} PBR, {} with a normal map, {} with _rmaos), {} missing (drawn with the default); the default in {} layers", drawn, pbr, normals, ao,
			missing.size(), uses.contains(0) ? uses.at(0) : 0);
		for (size_t i = 0; i < missing.size() && i < 20; ++i)
			std::println("  missing {}", missing[i]);
	}

	// The node given, or the world's LOD tree nodes (sw + k * level) over the cells with LAND or water.
	std::vector<std::pair<int, int>> tileNodes(const Args& a, const lod::LodSettings& settings, const world::Terrain& terrain)
	{
		std::vector<std::pair<int, int>> nodes;
		if (a.hasXY)
			nodes.push_back({a.x, a.y});
		else {
			const auto& b = terrain.cellBounds();
			const auto first = settings.chunkOf({b[0], b[1]}, a.level);
			for (int y = first[1]; y <= b[3]; y += a.level)
				for (int x = first[0]; x <= b[2]; x += a.level)
					if (settings.covers({x, y}))
						nodes.push_back({x, y});
		}
		return nodes;
	}

	// The installed texture at path, size x size (nullopt: none).
	std::optional<render::Image> installedTexture(const vfs::AssetSource& assets, const std::string& path, uint32_t size)
	{
		const auto bytes = assets.read(path);
		auto img = bytes ? render::loadDds(*bytes, size) : std::nullopt;
		if (img && (img->width != size || img->height != size))
			img = render::resample(*img, size, size);
		return img;
	}

	// --textures 1: the diffuse and normal map of each node (lod/TerrainBake) next to the installed
	// ones (xLODGen's): luminance mean / contrast of both, mean absolute difference; over the LAND
	// pixels, mean angle between the normals and their mean direction; --out writes our DDS, --png ours | installed.
	int bakeTextures(const Args& a, const WorldInputs& in, const world::Terrain& terrain, const vfs::AssetSource& assets, const lod::LodSettings& settings,
		const std::vector<std::pair<int, int>>& nodes, const lod::TerrainMaterial& fallback)
	{
		const auto start = std::chrono::steady_clock::now();
		const auto layers = world::TerrainLayers::build(in.lo, in.worldId);
		lod::TerrainTextureCache cache(assets);
		const lod::TerrainBakeInputs bake{layers, terrain, in.model, assets, settings, in.world->editorId, fallback, cache};
		lod::TerrainBakeConfig cfg;
		if (a.size)
			cfg.size = uint32_t(a.size);
		cfg.repeatsPerCell = static_cast<float>(a.terrainRepeatsPerCell);
		if (!a.normalDetail)
			cfg.normalStrength = 0;
		if (!a.terrainVertexColors)
			cfg.vertexColorStrength = 0;
		// Sums over pixels. Luminance in sRGB values (Rec. 709 weights) for mean / contrast. Log
		// luminance (linear light) of pixels drawn mostly from PBR textures for the tone curve
		// theirs = k * ours^g whose mean and spread match (moment matching; a regression would
		// flatten g with the pixel noise): those pixels are scale * albedo^gamma.
		struct Sums {
			double n = 0, o = 0, oo = 0, t = 0, tt = 0;
			void add(double ov, double tv) { n += 1, o += ov, oo += ov * ov, t += tv, tt += tv * tv; }
			void merge(const Sums& s) { n += s.n, o += s.o, oo += s.oo, t += s.t, tt += s.tt; }
			std::array<double, 2> mean() const { return {o / n, t / n}; }
			std::array<double, 2> spread() const
			{
				const auto [mo, mt] = mean();
				return {std::sqrt(std::max(0.0, oo / n - mo * mo)), std::sqrt(std::max(0.0, tt / n - mt * mt))};
			}
		};
		struct Row {
			bool baked = false, compared = false;
			Sums luma, fit;
			double diff = 0;
			bool normalCompared = false;
			double angle = 0;  // mean degrees between ours and theirs
			std::array<double, 3> ourNormal{}, theirNormal{};  // mean direction (east, up, north)
			lod::TerrainBakeStats stats;
		};
		std::vector<Row> rows(nodes.size());
		parallelFor(nodes.size(), 0, [&](size_t i) {
			const auto [x, y] = nodes[i];
			auto& r = rows[i];
			const auto baked = lod::bakeTerrainTextures(bake, a.level, x, y, cfg, &r.stats);
			if (!baked)
				return;  // as the meshes: a node without LAND keeps the installed tile
			r.baked = true;
			const auto& img = baked->diffuse;
			const auto path = lod::terrainTexturePath(bake.world, a.level, x, y), normalPath = lod::terrainTexturePath(bake.world, a.level, x, y, true);
			if (!a.out.empty()) {
				replaceFile(a.out / u8path(path), render::encodeDds(img, {.format = render::DdsFormat::BC1, .linearLightMips = true}));
				replaceFile(a.out / u8path(normalPath), render::encodeDds(baked->normal, {.format = render::DdsFormat::BC1}));
			}
			const auto theirs = installedTexture(assets, path, img.width);
			const auto theirNormal = installedTexture(assets, normalPath, img.width);
			if (theirNormal) {  // over the LAND pixels (the others are the installed normal again)
				const auto vec = [](const uint8_t* p) {
					std::array<double, 3> v{p[0] / 127.5 - 1, p[1] / 127.5 - 1, p[2] / 127.5 - 1};
					const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
					for (double& c : v)
						c /= l > 0 ? l : 1;
					return v;
				};
				double angle = 0, n = 0;
				for (size_t k = 0; k < img.rgba.size(); k += 4) {
					if (const auto s = baked->source[k / 4]; s != lod::TerrainPixel::Land && s != lod::TerrainPixel::LandPbr)
						continue;
					++n;
					const auto o = vec(&baked->normal.rgba[k]), t = vec(&theirNormal->rgba[k]);
					angle += std::acos(std::clamp(o[0] * t[0] + o[1] * t[1] + o[2] * t[2], -1.0, 1.0));
					for (size_t c = 0; c < 3; ++c)
						r.ourNormal[c] += o[c], r.theirNormal[c] += t[c];
				}
				r.normalCompared = n > 0;
				r.angle = n > 0 ? angle / n * 180 / std::numbers::pi : 0;
				for (size_t c = 0; c < 3; ++c)
					r.ourNormal[c] /= std::max(1.0, n), r.theirNormal[c] /= std::max(1.0, n);
			}
			r.compared = theirs.has_value();
			const auto luma = [](const uint8_t* p) { return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]; };
			const auto logLinear = [](const uint8_t* p) {
				using render::srgbToLinear;
				return std::log(std::max(1e-4, 0.2126 * srgbToLinear(p[0]) + 0.7152 * srgbToLinear(p[1]) + 0.0722 * srgbToLinear(p[2])));
			};
			double d = 0;
			for (size_t k = 0, px = 0; k < img.rgba.size(); k += 4, ++px) {
				const uint8_t* o = &img.rgba[k];
				const uint8_t* t = theirs ? &theirs->rgba[k] : o;
				r.luma.add(luma(o), luma(t));
				if (!theirs)
					continue;
				d += std::abs(int(o[0]) - int(t[0])) + std::abs(int(o[1]) - int(t[1])) + std::abs(int(o[2]) - int(t[2]));
				if (baked->source[px] == lod::TerrainPixel::LandPbr)
					r.fit.add(logLinear(o), logLinear(t));
			}
			r.diff = d / double(img.rgba.size() / 4 * 3);
			if (!a.png.empty()) {
				const auto name = std::format("{}.{}.{}.{}", bake.world, a.level, x, y);
				render::savePng(theirs ? render::hstack({&img, &*theirs}) : img, a.png / u8path(name + ".png"));
				render::savePng(theirNormal ? render::hstack({&baked->normal, &*theirNormal}) : baked->normal, a.png / u8path(name + "_n.png"));
			}
		});
		std::optional<std::ofstream> report;
		if (!a.report.empty()) {
			report = createFile(a.report);
			std::println(*report, "x\ty\tours mean\tours contrast\ttheirs mean\ttheirs contrast\tmean abs diff\tnormal angle\tdefault pixels\tinstalled pixels");
		}
		size_t baked = 0, compared = 0;
		double om = 0, oc = 0, tm = 0, tc = 0, diff = 0;
		lod::TerrainBakeStats total;
		Sums fit;
		size_t normals = 0;
		double angle = 0;
		std::array<double, 3> ourNormal{}, theirNormal{};
		for (size_t i = 0; i < rows.size(); ++i) {
			const auto& r = rows[i];
			if (!r.baked)
				continue;
			++baked;
			total += r.stats;
			const auto [mo, mt] = r.luma.mean();
			const auto [so, st] = r.luma.spread();
			om += mo, oc += so;
			if (r.compared)
				++compared, tm += mt, tc += st, diff += r.diff, fit.merge(r.fit);
			if (r.normalCompared) {
				++normals, angle += r.angle;
				for (size_t c = 0; c < 3; ++c)
					ourNormal[c] += r.ourNormal[c], theirNormal[c] += r.theirNormal[c];
			}
			const auto [x, y] = nodes[i];
			if (report)
				std::println(*report, "{}\t{}\t{:.1f}\t{:.1f}\t{}\t{}\t{}\t{}\t{}\t{}", x, y, mo, so, r.compared ? std::format("{:.1f}", mt) : "", r.compared ? std::format("{:.1f}", st) : "",
					r.compared ? std::format("{:.1f}", r.diff) : "", r.normalCompared ? std::format("{:.1f}", r.angle) : "", r.stats.defaultPixels, r.stats.installedPixels);
			if (a.hasXY)
				std::println("{}.{}.{}.{}: ours mean {:.1f} contrast {:.1f} ({} pixels mostly the default texture: no base); installed {}", bake.world, a.level, x, y, mo, so,
					r.stats.defaultBasePixels, r.compared ? std::format("mean {:.1f} contrast {:.1f}, mean abs diff {:.1f}", mt, st, r.diff) : "none");
			if (a.hasXY && r.normalCompared)
				std::println("  normals: mean angle {:.1f} deg; mean direction ours ({:.3f} {:.3f} {:.3f}) installed ({:.3f} {:.3f} {:.3f})", r.angle, r.ourNormal[0], r.ourNormal[1], r.ourNormal[2],
					r.theirNormal[0], r.theirNormal[1], r.theirNormal[2]);
		}
		if (report)
			finishFile(*report, a.report);
		const auto avg = [](double v, size_t n) { return n ? v / double(n) : 0.0; };
		std::println("{} level {}: {} textures baked at {} px in {:.1f} s ({} decodes); pixels from LAND {} ({} mostly the default texture: no base), installed tiles {}, default {}; {} texture files unreadable",
			bake.world, a.level, baked, cfg.size, secondsSince(start), cache.decodes(), total.landPixels, total.defaultBasePixels, total.installedPixels, total.defaultPixels, cache.unreadable());
		std::println("  ours:      mean {:.1f} contrast {:.1f}", avg(om, baked), avg(oc, baked));
		std::println("  installed: mean {:.1f} contrast {:.1f} over {} tiles; mean abs diff {:.1f} (0..255)", avg(tm, compared), avg(tc, compared), compared, avg(diff, compared));
		if (normals)
			std::println("  normals:   mean angle {:.1f} deg over {} tiles; mean direction (east up north) ours ({:.3f} {:.3f} {:.3f}) installed ({:.3f} {:.3f} {:.3f})", angle / double(normals), normals,
				ourNormal[0] / double(normals), ourNormal[1] / double(normals), ourNormal[2] / double(normals), theirNormal[0] / double(normals), theirNormal[1] / double(normals),
				theirNormal[2] / double(normals));
		if (fit.n > 0) {
			const auto [mo, mt] = fit.mean();
			const auto [so, st] = fit.spread();
			const double g = st / std::max(1e-6, so), k = std::exp(mt - g * mo);
			// ours = scale * albedo^gamma, so the matching constants are gamma * g and k * scale^g.
			std::println("  tone fit over {:.0f} mostly-PBR pixels (linear luminance): installed = {:.3f} * ours^{:.3f}; PBR constants that match: gamma {:.3f} scale {:.3f}", fit.n, k, g,
				cfg.pbrGamma * g, k * std::pow(cfg.pbrScale, g));
		}
		return 0;
	}

	struct Errors {
		std::vector<float> abs;
		float max = 0;
		double signedSum = 0;
		size_t uncovered = 0;
		std::string worst;  // where max is, for the summary

		void add(const std::vector<lod::HeightError>& e, const world::Terrain& terrain)
		{
			for (const auto& [i, j, v] : e)
				if (!v)
					++uncovered;
				else {
					abs.push_back(std::abs(*v));
					if (abs.back() > max) {
						max = abs.back();
						const float x = i * world::Terrain::kStep, y = j * world::Terrain::kStep;
						worst = std::format("({:.0f}, {:.0f}) cell {},{}: LAND {:.0f}, mesh {:+.0f}", x, y, floorDiv(i, world::Terrain::kGrid - 1), floorDiv(j, world::Terrain::kGrid - 1),
							terrain.vertexHeight(i, j).value_or(0), *v);
					}
					signedSum += *v;
				}
		}
		void merge(const Errors& o)
		{
			abs.insert(abs.end(), o.abs.begin(), o.abs.end());
			if (o.max > max)
				max = o.max, worst = o.worst;
			signedSum += o.signedSum;
			uncovered += o.uncovered;
		}
		std::string summary()
		{
			if (abs.empty())
				return std::format("no samples ({} uncovered)", uncovered);
			double sum = 0;
			for (float v : abs)
				sum += v;
			const auto p95 = abs.begin() + ptrdiff_t(abs.size() * 95 / 100);
			std::nth_element(abs.begin(), p95, abs.end());
			const auto over = [&](float t) { return 100.0 * double(std::ranges::count_if(abs, [t](float v) { return v > t; })) / double(abs.size()); };
			return std::format("|error| mean {:.1f} p95 {:.1f} max {:.0f}{}, over 256 {:.3f}% over 1024 {:.4f}%, bias {:+.1f} ({} samples, {} uncovered)", sum / double(abs.size()), *p95, max,
				worst.empty() ? "" : " at " + worst, over(256), over(1024), signedSum / double(abs.size()), abs.size(), uncovered);
		}
	};

}

int terrainTile(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	const vfs::Mo2Assets assets(in->mo2, pluginNames(in->files));
	const auto terrain = world::Terrain::build(in->lo, in->worldId);
	// The game ini's default landscape texture (PenguLOD TerrainDefaultTexture).
	const auto fallback = lod::defaultTerrainMaterial(assets, in->mo2.iniSetting("Landscape", "sDefaultLandDiffuseTexture"), in->mo2.iniSetting("Landscape", "sDefaultLandNormalTexture"));
	if (a.layers) {
		printLayers(world::TerrainLayers::build(in->lo, in->worldId), terrain, in->model, assets, fallback);
		return 0;
	}
	const int level = a.level;
	const auto settings = lod::readLodSettings(assets, in->world->editorId).value_or(lod::LodSettings{});
	const auto nodes = tileNodes(a, settings, terrain);
	if (a.textures)
		return bakeTextures(a, *in, terrain, assets, settings, nodes, fallback);
	std::optional<std::ofstream> report;
	if (!a.report.empty()) {
		report = createFile(a.report);
		std::println(*report, "x\ty\tours verts\tours tris\ttheirs verts\ttheirs tris\tours max\ttheirs max\tours water\ttheirs water");
	}
	const std::string world = in->world->editorId;
	Errors ours, theirs, written;
	size_t sameStructure = 0, compared = 0, unreadable = 0;
	std::map<std::string, size_t> structureDiffs;  // line only in ours / only installed -> tiles
	size_t built = 0, oracles = 0, oursOnly = 0, theirsOnly = 0, verts = 0, tris = 0, theirVerts = 0, theirTris = 0, defaultVerts = 0;
	size_t waterOurs = 0, waterTheirs = 0, waterBoth = 0;
	float waterDiff = 0;
	for (const auto& [x, y] : nodes) {
		const auto tile = lod::buildTerrainTile(terrain, level, x, y, {.maxError = a.error < 0 ? std::nullopt : std::optional<float>(float(a.error))});
		const auto bytes = assets.read(lod::terrainTilePath(world, level, x, y));
		const auto oracle = bytes ? lod::readTerrainTile(*bytes) : std::nullopt;
		if (tile) {
			// Written, read back (half precision) and its structure next to the installed tile's.
			const auto ourBytes = lod::writeTerrainTile(*tile, world, level, x, y);
			if (!a.out.empty())
				replaceFile(a.out / u8path(lod::terrainTilePath(world, level, x, y)), ourBytes);
			if (const auto back = lod::readTerrainTile(ourBytes))
				written.add(lod::heightErrors(terrain, level, x, y, back->positions, back->triangles), terrain);
			else
				++unreadable;
			const auto mine = nif::terrainLodStructure(ourBytes);
			const auto installed = bytes ? nif::terrainLodStructure(*bytes) : std::nullopt;
			if (mine && installed) {
				++compared;
				// Sorted lines, so a shape count differs too.
				if (*mine == *installed)
					++sameStructure;
				else {
					const std::multiset<std::string> m(mine->begin(), mine->end()), t(installed->begin(), installed->end());
					for (const auto& l : std::set<std::string>(m.begin(), m.end()))
						if (m.count(l) != t.count(l))
							++structureDiffs[std::format("ours {} installed {}: {}", m.count(l), t.count(l), l)];
					for (const auto& l : std::set<std::string>(t.begin(), t.end()))
						if (!m.contains(l))
							++structureDiffs[std::format("ours 0 installed {}: {}", t.count(l), l)];
				}
			}
		}
		if (!tile && !oracle)
			continue;
		oursOnly += tile && !oracle;
		theirsOnly += !tile && oracle;
		Errors one, oneTheirs;
		if (tile) {
			++built;
			verts += tile->positions.size();
			tris += tile->triangles.size();
			defaultVerts += tile->defaultHeightVertices;
			one.add(lod::heightErrors(terrain, level, x, y, tile->positions, tile->triangles), terrain);
			waterOurs += tile->water.size();
		}
		if (oracle) {
			++oracles;
			theirVerts += oracle->positions.size();
			theirTris += oracle->triangles.size();
			oneTheirs.add(lod::heightErrors(terrain, level, x, y, oracle->positions, oracle->triangles), terrain);
			waterTheirs += oracle->water.size();
		}
		if (tile && oracle)
			for (const auto& w : tile->water)
				if (const auto* o = findWater(oracle->water, w.x, w.y)) {
					++waterBoth;
					waterDiff = std::max(waterDiff, std::abs(o->height - w.height));
				}
		if (report)
			std::println(*report, "{}\t{}\t{}\t{}\t{}\t{}\t{:.0f}\t{:.0f}\t{}\t{}", x, y, tile ? tile->positions.size() : 0, tile ? tile->triangles.size() : 0,
				oracle ? oracle->positions.size() : 0, oracle ? oracle->triangles.size() : 0, one.max, oneTheirs.max, tile ? tile->water.size() : 0,
				oracle ? oracle->water.size() : 0);
		if (a.hasXY) {
			std::println("{}.{}.{}.{}: ours {} verts {} tris, {} water cells, {} vertices at the default height; {}", world, level, x, y,
				tile ? tile->positions.size() : 0, tile ? tile->triangles.size() : 0, tile ? tile->water.size() : 0, tile ? tile->defaultHeightVertices : 0,
				one.summary());
			if (tile && oracle) {
				const auto cellText = [&](int cx, int cy, float h) {
					return std::format(" ({},{} at {:.0f}{})", cx, cy, h, terrain.hasLand(x + cx, y + cy) ? "" : ", no LAND");
				};
				std::string mine, installedOnly;
				for (const auto& w : tile->water)
					if (!findWater(oracle->water, w.x, w.y))
						mine += cellText(w.x, w.y, w.height);
				for (const auto& w : oracle->water)
					if (!findWater(tile->water, w.x, w.y))
						installedOnly += cellText(w.x, w.y, w.height);
				std::println("  water only in ours:{}\n  water only installed:{}", mine.empty() ? " none" : mine, installedOnly.empty() ? " none" : installedOnly);
			}
			std::println("  installed: {}", oracle ? std::format("{} verts {} tris, {} water cells; {}", oracle->positions.size(), oracle->triangles.size(),
				oracle->water.size(), oneTheirs.summary()) : "none");
		}
		ours.merge(one);
		theirs.merge(oneTheirs);
	}
	if (report)
		finishFile(*report, a.report);
	std::println("{} level {}: {} tiles built ({} with no installed tile), {} installed ({} we have no LAND for)", world, level, built, oursOnly, oracles, theirsOnly);
	std::println("  ours:      {} verts {} tris ({} at the default height); {}", verts, tris, defaultVerts, ours.summary());
	std::println("  written:   {} (read back from our .btr: half precision){}", written.summary(), unreadable ? std::format("; {} tiles unreadable", unreadable) : "");
	std::println("  installed: {} verts {} tris; {}", theirVerts, theirTris, theirs.summary());
	std::println("  structure: {} of {} tiles the same as installed", sameStructure, compared);
	for (const auto& [line, tiles] : structureDiffs)
		std::println("    {} tiles, shapes {}", tiles, line);
	std::println("  water cells: ours {}, installed {}, both {} (height differs by at most {:.0f})", waterOurs, waterTheirs, waterBoth, waterDiff);
	return 0;
}

}
