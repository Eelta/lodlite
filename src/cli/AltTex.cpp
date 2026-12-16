#include "Cli.h"
#include "WorldInputs.h"

#include "ObjectChunk.h"
#include "PbrPatcher.h"
#include "WorldLod.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <print>

namespace lodlite::cli {

// Refs object LOD builds at one level whose base puts texture sets on some of its shapes (MODS),
// one row per swap: the texture set's diffuse / normal and how many shapes of the LOD model take it
// (FullModelMaterials::swapsTaken, the rule the build uses).
int altTextures(const Args& a)
{
	const auto in = openWorld(a);
	if (!in)
		return 1;
	const auto& model = in->model;
	WorldAssets wa(*in, a);
	auto& assets = wa.assets;
	const lod::AutoLodConfig autoLod;
	lod::MeshCache meshes(assets, nullptr, a.autoLod ? &autoLod : nullptr);  // as the world build: auto-LOD models count
	const auto pbr = lod::PbrPatcher::forPGLite(assets);
	lod::FullModelMaterials materials(assets, nullptr, pbr.get());
	const WorldRefs wr(*in, wa, a.level);

	std::map<std::pair<const world::BaseObject*, std::string>, size_t> rows;  // (base, LOD model) -> refs
	for (auto& cr : wr.refs) {
		if (const auto b = model.bases.find(cr.ref->base); b == model.bases.end() || b->second.alternates.empty())
			continue;  // before classifyRef: it loads (or generates) the LOD model
		if (auto o = lod::classifyRef(wr.req, cr, wr.twins, meshes); o && o->kind == lod::RefOutcome::Kind::Built)
			++rows[{o->base, o->model}];
	}
	std::string text = "base\trefs\tlod model\tfull model\tshape\tindex\ttexture set\tdiffuse\tnormal\tlod shapes\n";
	size_t swapCount = 0, taken = 0, refCount = 0, refsChanged = 0;
	for (auto& [key, n] : rows) {
		const auto& [base, lodModel] = key;
		const auto swaps = lod::textureSwaps(model, *base);
		const auto* lodMeshes = meshes.get(lodModel);
		const auto takenBy = lodMeshes ? materials.swapsTaken(*lodMeshes, base->model, swaps) : std::vector<int>{};
		refCount += n;
		refsChanged += std::ranges::any_of(takenBy, [](int s) { return s >= 0; }) ? n : 0;
		for (size_t k = 0; k < swaps.size(); ++k) {
			const auto& alt = base->alternates[k];
			const auto ts = model.textureSets.find(alt.textureSet);
			const char* set = ts != model.textureSets.end() ? ts->second.editorId.c_str() : alt.textureSet ? "(missing)" : "(none)";
			const auto shapes = std::ranges::count(takenBy, static_cast<int>(k));
			++swapCount;
			taken += shapes > 0;
			std::format_to(std::back_inserter(text), "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", base->editorId, n, lodModel, base->model, alt.shape, alt.index, set,
				swaps[k].diffuse, swaps[k].normal, shapes);
		}
	}
	std::println("{} level {}: {} refs of {} base/LOD model pairs with alternate textures; {} swaps, {} taken by LOD shapes; LOD changes for {} refs",
		a.world, a.level, refCount, rows.size(), swapCount, taken, refsChanged);
	if (a.report.empty())
		std::print("{}", text);
	else
		writeFile(a.report, text);
	return 0;
}

}
