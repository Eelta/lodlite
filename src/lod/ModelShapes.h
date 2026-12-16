#pragma once
// Which shapes of a model count where: solid geometry (what a loaded cell shows as an object) and
// ground-blend skirts (left out of LOD). Shared by the chunk builder, the audit and the LOD model pick.
#include "Nif.h"

#include <algorithm>
#include <vector>

namespace lodlite::lod {

// A shape using screen-space refraction (SLSF1_Refraction or SLSF1_Fire_Refraction) binds a
// normal/distortion map in texture slot 0, not diffuse color (water ripples, heat haze). Static
// object LOD strips those flags, which would draw the normal map as bright purple/cyan.
inline bool isRefractionShape(const nif::Mesh& m)
{
	constexpr uint32_t kSlsf1Refraction = 0x00008000, kSlsf1FireRefraction = 0x00010000;
	return (m.material.flags1 & (kSlsf1Refraction | kSlsf1FireRefraction)) != 0;
}

// A shape a loaded cell shows as a solid object: lit, non-refraction geometry.
inline bool isSolidShape(const nif::Mesh& m) { return m.material.shader == nif::Material::Shader::Lighting && !isRefractionShape(m); }
inline void keepSolidShapes(std::vector<nif::Mesh>& meshes) { std::erase_if(meshes, [](const nif::Mesh& m) { return !isSolidShape(m); }); }

// Ground-blend skirt: a shape with no vertex colours textured with a terrain tile (textures\\landscape\\<name>
// or AutoBlend's landscape\\blend\\, and their PBR / lodlite copies; not landscape\\roads, mountains,
// dirtcliffs, ...). Full models use it to fade into the full-detail ground; LOD terrain is coarser, so in
// LOD it stands off the ground as a smooth sheet (ERM's MountainTrim01:4 Snow01, RockCliff02:0 dirt02).
bool groundBlendShape(const nif::Mesh& m);
// Drops a model's ground-blend skirts, unless every shape is one (snow drifts, mineral pools: the
// model is the ground surface itself). Returns the shapes dropped.
size_t dropGroundBlend(std::vector<nif::Mesh>& meshes);

}
