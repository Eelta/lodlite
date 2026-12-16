#pragma once
// Directional material (a static's DNAM material object: snow, ash, moss...) on a copy of the
// static's model, the way the engine gives it to a placed reference in TESObjectSTAT::Clone3D
// (vtable slot 0x40): the material comes from the base form, single-pass materials are projected
// onto every lit shape of the copy. Copies made outside Clone3D (the mid ring) need this, or they
// are drawn bare (no snow past the loaded cells, snow once the real ref loads).

namespace lodlite::lod
{
	enum class DirectionalMaterial
	{
		kNone,       // not a static, or the static has no material
		kApplied,    // projected onto at least one shape
		kNoShape,    // material, but no shape takes it (skinned, tree, parallax, multilayer...)
		kMultipass,  // multipass material: the engine builds extra geometry for it; not applied
	};

	// Any thread: the copy must not be attached yet (the engine does this on its loader threads).
	DirectionalMaterial ApplyDirectionalMaterial(RE::NiAVObject& a_copy, const RE::TESBoundObject* a_base);
}
