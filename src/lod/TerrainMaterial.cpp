#include "TerrainMaterial.h"

#include "LodMaterials.h"
#include "vfs/AssetSource.h"
#include "world/Model.h"

namespace lodlite::lod {

namespace {
	std::string installed(const vfs::AssetSource& assets, std::string path) { return !path.empty() && assets.stamp(path) ? path : std::string(); }

	TerrainMaterial material(const vfs::AssetSource& assets, std::string diffuse, std::string normal)
	{
		TerrainMaterial m;
		m.pbr = diffuse.starts_with("textures\\pbr\\");
		if (m.pbr)
			m.ao = installed(assets, diffuse.substr(0, diffuse.size() - 4) + "_rmaos.dds");
		m.normal = installed(assets, std::move(normal));
		m.diffuse = std::move(diffuse);
		return m;
	}
}

TerrainMaterial defaultTerrainMaterial(const vfs::AssetSource& assets, const std::string& iniDiffuse, const std::string& iniNormal)
{
	return material(assets, iniDiffuse.empty() ? "textures\\landscape\\dirt02.dds" : texturesPath(iniDiffuse),
		iniNormal.empty() ? "textures\\landscape\\dirt02_n.dds" : texturesPath(iniNormal));
}

ResolvedTerrainMaterial resolveTerrainMaterial(const world::WorldModel& model, const vfs::AssetSource& assets, uint32_t landTexture, const TerrainMaterial& fallback)
{
	using enum TerrainMaterialMissing;
	if (!landTexture)
		return {fallback, None};
	const auto lt = model.landTextures.find(landTexture);
	if (lt == model.landTextures.end())
		return {fallback, LandTexture};
	const auto ts = model.textureSets.find(lt->second);
	if (ts == model.textureSets.end())
		return {fallback, TextureSet};
	if (ts->second.textures[0].empty())
		return {fallback, Diffuse};
	const std::string diffuse = texturesPath(ts->second.textures[0]);
	if (!assets.stamp(diffuse))
		return {fallback, File};
	return {material(assets, diffuse, texturesPath(ts->second.textures[1])), None};
}

}
