#include "Nif.h"
#include "NifBuild.h"
#include "NiflyIo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace nifly;

namespace lodlite::nif {

namespace {

	MatTransform grassGlobalTransform(const NifFile& nif, NiAVObject* obj)
	{
		NiNode* parent = nif.GetParentNode(obj);
		if (!parent)
			return {};
		MatTransform t = obj->transform;
		int depth = 0;
		for (NiNode* p = parent; nif.GetParentNode(p) && depth < 64; p = nif.GetParentNode(p), ++depth)
			t = p->transform.ComposeTransforms(t);
		return t;
	}

	bool grassHiddenInTree(const NifFile& nif, NiAVObject* obj)
	{
		int depth = 0;
		for (NiAVObject* o = obj; o && depth < 64; o = nif.GetParentNode(o), ++depth) {
			if (o->flags & 1)
				return true;
			const std::string& n = o->name.get();
			if (n.size() >= 12 && std::equal(n.begin(), n.begin() + 12, "editormarker",
				[](char a, char b) { return tolower(static_cast<unsigned char>(a)) == b; }))
				return true;
		}
		return false;
	}

	bool isFinite3(const Vector3& v) noexcept
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	bool isFinite2(const Vector2& v) noexcept
	{
		return std::isfinite(v.u) && std::isfinite(v.v);
	}

	float rotDet(const Matrix3& r) noexcept
	{
		return r[0].x * (r[1].y * r[2].z - r[1].z * r[2].y)
			- r[0].y * (r[1].x * r[2].z - r[1].z * r[2].x)
			+ r[0].z * (r[1].x * r[2].y - r[1].y * r[2].x);
	}

	bool readGrassMaterial(NifFile& nif, NiShape* shape, Material& m, uint32_t& clampMode)
	{
		auto& hdr = nif.GetHeader();
		NiShader* shader = nif.GetShader(shape);
		auto* ls = dynamic_cast<BSLightingShaderProperty*>(shader);
		if (!ls)
			return false;
		for (uint32_t i = 0; i < m.textures.size(); ++i)
			nif.GetTextureSlot(shape, m.textures[i], i);
		if (m.textures[0].empty())
			return false;

		m.shader = Material::Shader::Lighting;
		m.shaderType = ls->bslspShaderType;
		m.flags1 = ls->shaderFlags1;
		m.flags2 = ls->shaderFlags2;
		m.uvOffset = {ls->uvOffset.u, ls->uvOffset.v};
		m.uvScale = {ls->uvScale.u, ls->uvScale.v};
		m.emissive = {ls->emissiveColor.x, ls->emissiveColor.y, ls->emissiveColor.z};
		m.emissiveMult = ls->emissiveMultiple;
		m.glossiness = ls->glossiness;
		m.specular = {ls->specularColor.x, ls->specularColor.y, ls->specularColor.z};
		m.specularStrength = ls->specularStrength;
		m.alpha = ls->alpha;
		m.softLighting = ls->softlighting;
		m.rimPower = ls->rimlightPower;
		clampMode = ls->textureClampMode;

		if (auto* ap = hdr.GetBlock<NiAlphaProperty>(shape->AlphaPropertyRef())) {
			m.hasAlpha = true;
			m.alphaFlags = ap->flags;
			m.alphaThreshold = ap->threshold;
		}
		return true;
	}

}

std::optional<GrassMesh> readGrassMesh(const std::vector<uint8_t>& bytes)
{
	try {
		NifFile nif;
		if (!load(bytes, nif))
			return std::nullopt;

		GrassMesh out;
		std::string primaryMatKey;
		bool found = false;

		for (NiShape* shape : nif.GetShapes()) {
			if (!shape || grassHiddenInTree(nif, shape) || shape->IsSkinned())
				continue;

			std::vector<Vector3> verts;
			std::vector<Triangle> tris;
			if (!nif.GetVertsForShape(shape, verts) || verts.empty() || !shape->GetTriangles(tris) || tris.empty())
				continue;
			std::vector<Vector2> uvs;
			if (!nif.GetUvsForShape(shape, uvs) || uvs.size() != verts.size())
				continue;

			Material mat;
			uint32_t clampMode = 3;
			if (!readGrassMaterial(nif, shape, mat, clampMode))
				continue;

			const std::string mk = mat.key();
			if (found && mk != primaryMatKey)
				return std::nullopt;  // multi-material grass NIF: do not collapse incompatible materials into 1 shape

			const auto* norms = nif.GetNormalsForShape(shape);
			const bool shapeHasNorms = norms && norms->size() == verts.size();
			const auto* bs = dynamic_cast<BSTriShape*>(shape);
			const bool shapeFullPrec = bs ? bs->IsFullPrecision() : false;
			const bool shapeHasTangents = bs ? bs->HasTangents() : shapeHasNorms;
			const bool shapeHasColors = bs ? bs->HasVertexColors() : shape->HasVertexColors();

			std::vector<Color4> colors;
			if (shapeHasColors)
				nif.GetColorsForShape(shape, colors);
			const bool validColors = shapeHasColors && colors.size() == verts.size();

			if (!found) {
				out.name = shape->name.get().empty() ? "Grass" : shape->name.get();
				out.material = std::move(mat);
				out.clampMode = clampMode;
				out.fullPrecision = shapeFullPrec;
				out.hasNormals = shapeHasNorms;
				out.hasTangents = shapeHasTangents && shapeHasNorms;
				out.hasColors = validColors;
				primaryMatKey = mk;
				found = true;
			} else {
				if (out.hasNormals != shapeHasNorms || out.hasColors != validColors)
					return std::nullopt;
				out.fullPrecision = out.fullPrecision || shapeFullPrec;
				out.hasTangents = out.hasTangents || (shapeHasTangents && shapeHasNorms);
			}

			const MatTransform xf = grassGlobalTransform(nif, shape);
			const bool flipWinding = (xf.scale < 0.0f) ^ (rotDet(xf.rotation) < 0.0f);
			const uint32_t baseVert = static_cast<uint32_t>(out.positions.size());
			if (baseVert + verts.size() > kMaxShapeVertices)
				return std::nullopt;

			out.positions.reserve(baseVert + verts.size());
			out.uvs.reserve(baseVert + verts.size());
			if (out.hasNormals)
				out.normals.reserve(baseVert + verts.size());
			if (out.hasColors)
				out.colors.reserve(baseVert + verts.size());

			for (size_t i = 0; i < verts.size(); ++i) {
				Vector3 p = xf.ApplyTransform(verts[i]);
				if (!isFinite3(p) || !isFinite2(uvs[i]))
					return std::nullopt;
				out.positions.push_back({p.x, p.y, p.z});
				out.uvs.push_back({uvs[i].u, uvs[i].v});
				if (out.hasNormals) {
					Vector3 n = xf.rotation * (*norms)[i];
					const float len = n.length();
					if (std::isfinite(len) && len > 1e-6f)
						n /= len;
					else
						n = Vector3(0.0f, 0.0f, 1.0f);
					out.normals.push_back({n.x, n.y, n.z});
				}
				if (out.hasColors) {
					const auto& c = colors[i];
					out.colors.push_back({
						std::isfinite(c.r) ? std::clamp(c.r, 0.0f, 1.0f) : 1.0f,
						std::isfinite(c.g) ? std::clamp(c.g, 0.0f, 1.0f) : 1.0f,
						std::isfinite(c.b) ? std::clamp(c.b, 0.0f, 1.0f) : 1.0f,
						std::isfinite(c.a) ? std::clamp(c.a, 0.0f, 1.0f) : 1.0f});
				}
			}

			out.triangles.reserve(out.triangles.size() + tris.size());
			for (const auto& t : tris) {
				if (t.p1 >= verts.size() || t.p2 >= verts.size() || t.p3 >= verts.size())
					continue;
				if (t.p1 == t.p2 || t.p2 == t.p3 || t.p3 == t.p1)
					continue;
				if (flipWinding)
					out.triangles.push_back({baseVert + t.p1, baseVert + t.p3, baseVert + t.p2});
				else
					out.triangles.push_back({baseVert + t.p1, baseVert + t.p2, baseVert + t.p3});
			}
		}

		if (!found || out.positions.size() < 3 || out.triangles.empty())
			return std::nullopt;
		return out;
	} catch (...) {
		return std::nullopt;
	}
}

std::vector<uint8_t> writeGrassLodModel(const GrassMesh& mesh)
{
	checkShapeSize("grass LOD shape '" + mesh.name + "'", mesh.positions.size(), mesh.triangles.size());

	NiVersion ver = NiVersion::getSSE();
	NifFile nif;
	nif.Create(ver);
	auto& hdr = nif.GetHeader();

	NiNode* root = nif.GetRootNode();
	root->name.get() = "Scene Root";
	root->flags = 0xE;
	root->transform = MatTransform{};  // strictly identity for GrassMeshLibrary::FindLODShape

	std::vector<Vector3> verts;
	std::vector<Vector2> uvs;
	std::vector<Vector3> norms;
	verts.reserve(mesh.positions.size());
	uvs.reserve(mesh.positions.size());
	const bool writeNorms = mesh.hasNormals && mesh.normals.size() == mesh.positions.size();
	if (writeNorms)
		norms.reserve(mesh.positions.size());

	for (size_t i = 0; i < mesh.positions.size(); ++i) {
		const auto& p = mesh.positions[i];
		if (mesh.fullPrecision)
			verts.emplace_back(p[0], p[1], p[2]);
		else
			verts.emplace_back(clampHalf(p[0]), clampHalf(p[1]), clampHalf(p[2]));
		uvs.emplace_back(mesh.uvs[i][0], mesh.uvs[i][1]);
		if (writeNorms)
			norms.emplace_back(mesh.normals[i][0], mesh.normals[i][1], mesh.normals[i][2]);
	}

	std::vector<Triangle> tris;
	tris.reserve(mesh.triangles.size());
	for (const auto& t : mesh.triangles)
		tris.emplace_back(static_cast<uint16_t>(t[0]), static_cast<uint16_t>(t[1]), static_cast<uint16_t>(t[2]));

	auto shape = std::make_unique<BSTriShape>();
	shape->name.get() = mesh.name.empty() ? "Grass" : mesh.name;
	shape->transform = MatTransform{};  // strictly identity for GrassMeshLibrary::FindLODShape
	populateTriShape(*shape, verts, tris, &uvs, writeNorms ? &norms : nullptr);
	shape->SetFullPrecision(mesh.fullPrecision);
	if (writeNorms && !mesh.hasTangents)
		shape->SetTangents(false);

	const bool writeColors = mesh.hasColors && mesh.colors.size() == mesh.positions.size();
	shape->SetVertexColors(writeColors);
	if (writeColors) {
		for (size_t i = 0; i < mesh.colors.size() && i < shape->vertData.size(); ++i)
			for (int c = 0; c < 4; ++c)
				shape->vertData[i].colorData[c] = static_cast<uint8_t>(std::clamp(mesh.colors[i][c], 0.0f, 1.0f) * 255.0f + 0.5f);
	}

	auto texset = std::make_unique<BSShaderTextureSet>(ver);
	for (size_t i = 0; i < mesh.material.textures.size() && i < texset->textures.size(); ++i)
		texset->textures[i].get() = mesh.material.textures[i];
	const uint32_t texsetId = hdr.AddBlock(std::move(texset));

	auto shader = std::make_unique<BSLightingShaderProperty>();
	shader->bslspShaderType = mesh.material.shaderType;
	shader->shaderFlags1 = mesh.material.flags1;
	shader->shaderFlags2 = mesh.material.flags2;
	shader->uvOffset = Vector2(mesh.material.uvOffset[0], mesh.material.uvOffset[1]);
	shader->uvScale = Vector2(mesh.material.uvScale[0], mesh.material.uvScale[1]);
	shader->emissiveColor = Vector3(mesh.material.emissive[0], mesh.material.emissive[1], mesh.material.emissive[2]);
	shader->emissiveMultiple = mesh.material.emissiveMult;
	shader->textureClampMode = mesh.clampMode;
	shader->alpha = mesh.material.alpha;
	shader->glossiness = mesh.material.glossiness;
	shader->specularColor = Vector3(mesh.material.specular[0], mesh.material.specular[1], mesh.material.specular[2]);
	shader->specularStrength = mesh.material.specularStrength;
	shader->softlighting = mesh.material.softLighting;
	shader->rimlightPower = mesh.material.rimPower;
	shader->textureSetRef.index = texsetId;
	shape->ShaderPropertyRef()->index = hdr.AddBlock(std::move(shader));

	if (mesh.material.hasAlpha) {
		auto alpha = std::make_unique<NiAlphaProperty>();
		alpha->flags = mesh.material.alphaFlags;
		alpha->threshold = mesh.material.alphaThreshold;
		shape->AlphaPropertyRef()->index = hdr.AddBlock(std::move(alpha));
	}

	root->childRefs.AddBlockRef(hdr.AddBlock(std::move(shape)));
	return save(nif);
}

}
