#pragma once
// Read-only views of game objects as json: references, their 3D, scene graph nodes and LOD shapes.
namespace Probe
{
	std::string Hex(std::uint32_t a_value);
	json        Point(const RE::NiPoint3& a_p);

	// A reference: ids, owning file, base object and model, placement, state, and a summary of its 3D.
	json DescribeRef(RE::TESObjectREFR* a_ref, bool a_withGeometry);

	// One scene graph object: type, name, flags, cull state, world bound, fade, and for geometry its
	// shader flags, alpha property and segment states (BSSubIndexTriShape: LOD chunks hide cells by segment).
	json DescribeNode(RE::NiAVObject* a_object);

	// Names of the parents up to the scene root (shows whether the object is attached at all).
	json ParentChain(RE::NiAVObject* a_object);

	// Depth-first walk below a_root; a_visit returns false to stop the walk.
	void Walk(RE::NiAVObject* a_root, const std::function<bool(RE::NiAVObject*, int)>& a_visit, int a_depth = 0);
}
