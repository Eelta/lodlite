#include "Inspect.h"

namespace Probe
{
	std::string Hex(std::uint32_t a_value)
	{
		return std::format("{:08X}", a_value);
	}

	json Point(const RE::NiPoint3& a_p)
	{
		return json::array({ std::round(a_p.x * 10.0f) / 10.0f, std::round(a_p.y * 10.0f) / 10.0f, std::round(a_p.z * 10.0f) / 10.0f });
	}

	namespace
	{
		const char* TypeName(RE::NiAVObject* a_object)
		{
			const auto* rtti = a_object ? a_object->GetRTTI() : nullptr;
			return rtti && rtti->GetName() ? rtti->GetName() : "?";
		}

		std::string FileName(const RE::TESForm* a_form)
		{
			const auto* file = a_form ? a_form->GetFile(0) : nullptr;
			return file ? std::string(file->GetFilename()) : std::string();
		}

		std::string SegmentStates(RE::NiAVObject* a_object)
		{
			if (!a_object->GetRTTI() || std::string_view(TypeName(a_object)) != "BSSubIndexTriShape") {
				return {};
			}
			auto*       shape = static_cast<RE::BSSubIndexTriShape*>(a_object);
			const auto& data = shape->GetSubIndexedTrishapeRuntimeData();
			std::string out;
			for (std::uint32_t i = 0; i < data.numSegments && i < 64 && data.segmentData; ++i) {
				out += std::format("{}{}:{:02X}/{:02X}", i ? " " : "", i, data.segmentData[i].flags, data.segmentData[i].unkFlags);
			}
			return std::format("n={} unk={} nonSegmented={} [{}]", data.numSegments, data.unkSegCount, data.nonSegmented, out);
		}
	}

	json ParentChain(RE::NiAVObject* a_object)
	{
		json chain = json::array();
		for (auto* p = a_object ? a_object->parent : nullptr; p && chain.size() < 16; p = p->parent) {
			chain.push_back(std::format("{} '{}'{}", TypeName(p), p->name.c_str(), p->GetAppCulled() ? " CULLED" : ""));
		}
		return chain;
	}

	json DescribeNode(RE::NiAVObject* a_object)
	{
		json j;
		j["type"] = TypeName(a_object);
		j["name"] = a_object->name.c_str();
		const auto flags = a_object->GetFlags().underlying();
		j["flags"] = Hex(static_cast<std::uint32_t>(flags));
		j["hidden"] = (flags & 1) != 0;
		j["culled"] = a_object->GetAppCulled();
		j["pos"] = Point(a_object->world.translate);
		j["scale"] = a_object->world.scale;
		j["bound"] = { { "c", Point(a_object->worldBound.center) }, { "r", std::round(a_object->worldBound.radius) } };
		if (auto* fade = a_object->AsFadeNode()) {
			j["fade"] = fade->GetRuntimeData().currentFade;
		}
		if (auto* node = a_object->AsNode()) {
			j["children"] = node->GetChildren().size();
		}
		if (auto* geometry = a_object->AsGeometry()) {
			const auto& data = geometry->GetGeometryRuntimeData();
			if (auto* shader = data.shaderProperty.get()) {
				j["shader"] = { { "type", shader->GetRTTI() ? shader->GetRTTI()->GetName() : "?" },
					{ "flags", std::format("{:016X}", shader->flags.underlying()) },
					{ "alpha", shader->alpha } };
			}
			if (auto* alpha = data.alphaProperty.get()) {
				j["alphaProperty"] = { { "flags", std::format("{:04X}", alpha->alphaFlags) }, { "threshold", alpha->alphaThreshold } };
			}
			j["rendererData"] = data.rendererData != nullptr;
			if (auto segments = SegmentStates(a_object); !segments.empty()) {
				j["segments"] = segments;
			}
		}
		return j;
	}

	void Walk(RE::NiAVObject* a_root, const std::function<bool(RE::NiAVObject*, int)>& a_visit, int a_depth)
	{
		if (!a_root || !a_visit(a_root, a_depth)) {
			return;
		}
		if (auto* node = a_root->AsNode()) {
			for (auto& child : node->GetChildren()) {
				if (child) {
					Walk(child.get(), a_visit, a_depth + 1);
				}
			}
		}
	}

	json DescribeRef(RE::TESObjectREFR* a_ref, bool a_withGeometry)
	{
		json j;
		j["id"] = Hex(a_ref->GetFormID());
		j["file"] = FileName(a_ref);
		auto* base = a_ref->GetBaseObject();
		if (base) {
			j["base"] = Hex(base->GetFormID());
			j["baseFile"] = FileName(base);
			j["baseType"] = RE::FormTypeToString(base->GetFormType());
			if (const char* edid = base->GetFormEditorID(); edid && *edid) {
				j["baseEdid"] = edid;
			}
			if (auto* model = base->As<RE::TESModel>()) {
				j["model"] = model->GetModel();
			}
		}
		j["pos"] = Point(a_ref->GetPosition());
		j["angle"] = Point(a_ref->GetAngle());
		j["scale"] = a_ref->GetScale();
		j["disabled"] = a_ref->IsDisabled();
		j["deleted"] = a_ref->IsDeleted();
		j["persistent"] = a_ref->IsPersistent();
		if (auto* cell = a_ref->GetParentCell()) {
			if (cell->IsExteriorCell()) {
				if (auto* xy = cell->GetCoordinates()) {
					j["cell"] = json::array({ xy->cellX, xy->cellY });
				}
			}
			j["cellId"] = Hex(cell->GetFormID());
			j["cellAttached"] = cell->IsAttached();
		}
		auto* root = a_ref->Get3D();
		j["loaded3D"] = root != nullptr;
		if (root) {
			j["node"] = DescribeNode(root);
			j["parents"] = ParentChain(root);
			if (a_withGeometry) {
				json shapes = json::array();
				Walk(root, [&](RE::NiAVObject* a_object, int) {
					if (a_object->AsGeometry() && shapes.size() < 64) {
						shapes.push_back(DescribeNode(a_object));
					}
					return true;
				});
				j["geometry"] = std::move(shapes);
			}
		}
		return j;
	}
}
