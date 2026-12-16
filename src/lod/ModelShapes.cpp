#include "ModelShapes.h"
#include "util/Text.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace lodlite::lod {

bool groundBlendShape(const nif::Mesh& m)
{
	if (!m.colors.empty())
		return false;
	std::string p = lower(m.material.textures[0]);
	std::ranges::replace(p, '/', '\\');
	for (std::string_view prefix : {"data\\", "textures\\", "lodlite\\", "pbr\\"})
		if (p.starts_with(prefix))
			p.erase(0, prefix.size());
	const size_t slash = p.find_last_of('\\');
	if (slash == std::string::npos)
		return false;
	const std::string_view folder = std::string_view(p).substr(0, slash);
	return folder == "landscape" || folder == "landscape\\blend";
}

size_t dropGroundBlend(std::vector<nif::Mesh>& meshes)
{
	if (std::ranges::all_of(meshes, groundBlendShape))
		return 0;
	return std::erase_if(meshes, groundBlendShape);
}

}
