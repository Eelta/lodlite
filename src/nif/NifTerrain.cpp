#include "Nif.h"
#include "NifBuild.h"
#include "NiflyIo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace nifly;

namespace lodlite::nif {

namespace {
	constexpr uint32_t kLandShaderType = 18;  // LOD landscape
	constexpr uint32_t kLandFlags1 = 0x80401000, kLandFlags2 = 0x3;

	// Shape-space vertices (world / scale) and 16-bit triangles of one shape, in the given triangle order.
	void shapeData(const char* what, const std::vector<std::array<float, 3>>& positions, const std::vector<std::array<uint32_t, 3>>& triangles,
		const std::vector<uint32_t>& order, float scale, std::vector<Vector3>& verts, std::vector<Triangle>& tris, Bounds& box)
	{
		checkShapeSize(std::string("terrain LOD ") + what, positions.size(), triangles.size());
		const float s = safeDivScale(scale);
		for (const auto& p : positions) {
			const float hx = clampHalf(p[0] / s), hy = clampHalf(p[1] / s), hz = clampHalf(p[2] / s);
			verts.emplace_back(hx, hy, hz);
			box.add(hx * s, hy * s, hz * s);
		}
		for (uint32_t t : order) {
			if (t >= triangles.size())
				continue;
			const auto& v = triangles[t];
			tris.emplace_back(static_cast<uint16_t>(v[0]), static_cast<uint16_t>(v[1]), static_cast<uint16_t>(v[2]));
		}
	}

	std::vector<uint32_t> identity(size_t n)
	{
		std::vector<uint32_t> order(n);
		for (uint32_t i = 0; i < n; ++i)
			order[i] = i;
		return order;
	}

	// Half precision position (+ UV), nothing else: the engine lights terrain LOD from its normal map.
	void plainVertices(BSTriShape& shape, bool uvs, float scale)
	{
		if (!uvs)
			shape.SetUVs(false);
		shape.SetSkinned(false);
		shape.SetNormals(false);
		shape.SetTangents(false);
		shape.SetVertexColors(false);
		shape.SetFullPrecision(false);
		shape.flags = 0xE;
		shape.transform.scale = scale;
	}
}

std::vector<uint8_t> writeTerrainLod(const TerrainLod& tile)
{
	NiVersion ver = NiVersion::getSSE();
	NifFile nif;
	nif.Create(ver);
	auto& hdr = nif.GetHeader();

	Bounds landBox;
	std::vector<Vector3> verts;
	std::vector<Triangle> tris;
	shapeData("land", tile.positions, tile.triangles, identity(tile.triangles.size()), tile.scale, verts, tris, landBox);
	std::vector<Vector2> uvs;
	for (const auto& uv : tile.uvs)
		uvs.emplace_back(uv[0], uv[1]);
	auto land = std::make_unique<BSTriShape>();
	populateTriShape(*land, verts, tris, &uvs, nullptr);
	land->name.get() = "land";
	plainVertices(*land, true, tile.scale);
	auto texset = std::make_unique<BSShaderTextureSet>(ver);
	texset->textures[0].get() = tile.diffuse;
	texset->textures[1].get() = tile.normal;
	auto shader = std::make_unique<BSLightingShaderProperty>();
	shader->bslspShaderType = kLandShaderType;
	shader->shaderFlags1 = kLandFlags1;
	shader->shaderFlags2 = kLandFlags2;
	shader->softlighting = 0;  // as xLODGen (nifly's defaults are 0.3 / 2)
	shader->rimlightPower = 0;
	shader->textureClampMode = 0;
	shader->textureSetRef.index = hdr.AddBlock(std::move(texset));
	land->ShaderPropertyRef()->index = hdr.AddBlock(std::move(shader));
	const uint32_t landId = hdr.AddBlock(std::move(land));

	Bounds waterBox;
	std::vector<uint32_t> waterIds;
	for (const auto& w : tile.water) {
		std::vector<Vector3> wv;
		std::vector<Triangle> wt;
		std::unique_ptr<BSTriShape> shape;
		if (!w.segments.empty() && w.segments.size() == w.triangles.size()) {
			const uint32_t maxSeg = *std::max_element(w.segments.begin(), w.segments.end());
			if (maxSeg >= 1024u * 1024u)
				throw std::length_error("terrain LOD water segment index out of range");
			// Segments up to the highest cell used, as xLODGen writes them.
			std::vector<BSGeometrySegmentData> segs(size_t(maxSeg) + 1);
			shapeData("water", w.positions, w.triangles, segmentOrder(w.segments, segs), tile.scale, wv, wt, waterBox);
			auto sits = std::make_unique<BSSubIndexTriShape>();
			populateTriShape(*sits, wv, wt, nullptr, nullptr);
			sits->SetSegments(segs);
			shape = std::move(sits);
		} else {
			shapeData("water", w.positions, w.triangles, identity(w.triangles.size()), tile.scale, wv, wt, waterBox);
			shape = std::make_unique<BSTriShape>();
			populateTriShape(*shape, wv, wt, nullptr, nullptr);
		}
		plainVertices(*shape, false, tile.scale);
		waterIds.push_back(hdr.AddBlock(std::move(shape)));
	}

	Bounds all = landBox;
	if (!waterIds.empty())
		all.add(waterBox);
	// The root: a BSMultiBoundNode in place of the NiNode Create made.
	const uint32_t rootId = hdr.GetBlockID(nif.GetRootNode());
	auto rootNode = multiBoundNode(hdr, BSCP_CULL_ALLPASS, all);
	rootNode->name.get() = "chunk";
	rootNode->childRefs.AddBlockRef(landId);
	if (!waterIds.empty()) {
		auto waterNode = multiBoundNode(hdr, BSCP_CULL_ALLPASS, waterBox);
		waterNode->name.get() = "WATER";
		for (uint32_t id : waterIds)
			waterNode->childRefs.AddBlockRef(id);
		rootNode->childRefs.AddBlockRef(hdr.AddBlock(std::move(waterNode)));
	}
	hdr.ReplaceBlock(rootId, std::move(rootNode));
	return save(nif);
}

std::optional<std::vector<std::string>> terrainLodStructure(const std::vector<uint8_t>& bytes)
{
	NifFile nif;
	if (!load(bytes, nif))
		return std::nullopt;
	std::vector<std::string> lines;
	char b[512];
	auto& hdr = nif.GetHeader();
	const auto nodeText = [&](NiNode* n) {
		std::string s = std::string(n->GetBlockName()) + " '" + n->name.get() + "'";
		if (auto* mbn = dynamic_cast<BSMultiBoundNode*>(n))
			s += " cull=" + std::to_string(static_cast<int>(mbn->cullingMode)) + (hdr.GetBlock<BSMultiBound>(mbn->multiBoundRef) ? " multibound" : "");
		return s;
	};
	NiNode* root = nif.GetRootNode();
	if (!root)
		return std::nullopt;
	lines.push_back("root " + nodeText(root));
	for (NiShape* shape : nif.GetShapes()) {
		auto* ts = dynamic_cast<BSTriShape*>(shape);
		std::string line = std::string("shape ") + shape->GetBlockName() + " '" + shape->name.get() + "'";
		if (NiNode* parent = nif.GetParentNode(shape))
			line += " under " + nodeText(parent);
		const auto& t = shape->transform;
		snprintf(b, sizeof b, " s=%g t=(%g,%g,%g)", t.scale, t.translation.x, t.translation.y, t.translation.z);
		line += b;
		if (ts) {
			snprintf(b, sizeof b, " desc=0x%llX fullprec=%d", static_cast<unsigned long long>(ts->vertexDesc.GetFlags()), ts->IsFullPrecision());
			line += b;
		}
		if (auto* ls = hdr.GetBlock<BSLightingShaderProperty>(shape->ShaderPropertyRef())) {
			snprintf(b, sizeof b, " shader type=%u f1=0x%08X f2=0x%08X clamp=%u soft=%g rim=%g", ls->bslspShaderType, ls->shaderFlags1, ls->shaderFlags2,
				ls->textureClampMode, ls->softlighting, ls->rimlightPower);
			line += b;
			for (uint32_t k = 0; k < 9; ++k) {
				std::string tex;
				nif.GetTextureSlot(shape, tex, k);
				if (!tex.empty()) {
					std::transform(tex.begin(), tex.end(), tex.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					line += " [" + std::to_string(k) + "]" + tex;
				}
			}
		} else if (shape->ShaderPropertyRef()->IsEmpty())
			line += " no shader";
		else
			line += " other shader";
		if (auto* sits = dynamic_cast<BSSubIndexTriShape*>(shape)) {
			// Every triangle of segment k in cell k (x * level + y, level = shape scale), and segments up to the last cell used?
			std::vector<Vector3> v;
			std::vector<Triangle> tr;
			nif.GetVertsForShape(sits, v);
			sits->GetTriangles(tr);
			const int level = static_cast<int>(std::lround(t.scale));
			const auto segs = sits->GetSegments();
			bool byCell = level > 0 && !segs.empty() && segs.back().numTris > 0;
			for (size_t k = 0; k < segs.size() && byCell; ++k)
				for (uint32_t i = segs[k].index / 3; i < segs[k].index / 3 + segs[k].numTris && byCell; ++i) {
					if (i >= tr.size())
						byCell = false;
					else {
						const float cx = (v[tr[i].p1].x + v[tr[i].p2].x + v[tr[i].p3].x) / 3 * t.scale / 4096.0f;
						const float cy = (v[tr[i].p1].y + v[tr[i].p2].y + v[tr[i].p3].y) / 3 * t.scale / 4096.0f;
						byCell = static_cast<int>(std::floor(cx)) * level + static_cast<int>(std::floor(cy)) == static_cast<int>(k);
					}
				}
			line += byCell ? " segments by cell" : " segments not by cell";
		}
		lines.push_back(std::move(line));
	}
	std::sort(lines.begin(), lines.end());
	return lines;
}

}
