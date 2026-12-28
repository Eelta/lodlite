#pragma once
// Shape and culling-node building blocks the nif writers share (internal: it includes nifly).
#include <NifFile.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "Nif.h"

namespace lodlite::nif {

// Deterministic O(N) double-precision enclosing sphere. Replaces nifly's BoundingSphere(verts),
// whose float-precision Miniball<float> enters an infinite allocation loop on large/near-concyclic
// LOD chunks because Miniball::default_tol (1e-10) is smaller than float epsilon.
inline nifly::BoundingSphere fastBoundingSphere(const std::vector<nifly::Vector3>& verts)
{
	if (verts.empty())
		return {};
	double loX = verts[0].x, loY = verts[0].y, loZ = verts[0].z;
	double hiX = loX, hiY = loY, hiZ = loZ;
	for (const auto& v : verts) {
		loX = std::min<double>(loX, v.x);
		loY = std::min<double>(loY, v.y);
		loZ = std::min<double>(loZ, v.z);
		hiX = std::max<double>(hiX, v.x);
		hiY = std::max<double>(hiY, v.y);
		hiZ = std::max<double>(hiZ, v.z);
	}
	const double cx = 0.5 * (loX + hiX), cy = 0.5 * (loY + hiY), cz = 0.5 * (loZ + hiZ);
	double maxR2 = 0.0;
	for (const auto& v : verts) {
		const double dx = v.x - cx, dy = v.y - cy, dz = v.z - cz;
		maxR2 = std::max(maxR2, dx * dx + dy * dy + dz * dz);
	}
	return nifly::BoundingSphere(nifly::Vector3(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(cz)),
		static_cast<float>(std::sqrt(maxR2)));
}

// Populates a BSTriShape / BSSubIndexTriShape identically to nifly's BSTriShape::Create(),
// except using fastBoundingSphere() instead of nifly's Miniball<float> BoundingSphere(verts).
inline void populateTriShape(nifly::BSTriShape& shape, const std::vector<nifly::Vector3>& verts,
	const std::vector<nifly::Triangle>& tris, const std::vector<nifly::Vector2>* uvs,
	const std::vector<nifly::Vector3>* normals)
{
	shape.flags = 0xE;
	const uint16_t numVerts = static_cast<uint16_t>(std::min<size_t>(verts.size(), std::numeric_limits<uint16_t>::max()));
	const uint32_t numTris = numVerts == 0 ? 0u : static_cast<uint32_t>(std::min<size_t>(tris.size(), std::numeric_limits<uint16_t>::max()));
	const bool hasUvs = uvs && uvs->size() == numVerts;

	std::vector<nifly::BSVertexData> vdata(numVerts);
	for (uint16_t i = 0; i < numVerts; ++i) {
		auto& d = vdata[i];
		d.vert = verts[i];
		if (hasUvs)
			d.uv = (*uvs)[i];
		d.bitangentX = 0.0f;
		d.bitangentY = 0;
		d.bitangentZ = 0;
		d.normal[0] = d.normal[1] = d.normal[2] = 0;
		std::memset(d.colorData, 255, 4);
		std::memset(d.weights, 0, sizeof(float) * 4);
		std::memset(d.weightBones, 0, 4);
		d.eyeData = 0.0f;
	}
	shape.SetVertexData(vdata);
	shape.SetUVs(hasUvs);
	shape.SetSkinned(false);

	std::vector<nifly::Triangle> tcopy(tris.begin(), tris.begin() + numTris);
	shape.SetTriangles(tcopy);
	shape.UpdateRawVertices();
	shape.SetBounds(fastBoundingSphere(verts));

	if (normals && normals->size() == numVerts) {
		shape.SetNormals(*normals);
		shape.CalcTangentSpace();
	} else {
		shape.SetNormals(false);
		shape.SetTangents(false);
	}
}

inline float clampHalf(float v) noexcept
{
	constexpr float kHalfMax = 65504.0f;
	return std::isfinite(v) ? std::clamp(v, -kHalfMax, kHalfMax) : 0.0f;
}

inline float safeDivScale(float scale) noexcept
{
	return (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
}

struct Bounds {
	nifly::Vector3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
	bool empty() const noexcept { return lo.x > hi.x || lo.y > hi.y || lo.z > hi.z; }
	void add(float x, float y, float z)
	{
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
			return;
		lo.x = std::min(lo.x, x), lo.y = std::min(lo.y, y), lo.z = std::min(lo.z, z);
		hi.x = std::max(hi.x, x), hi.y = std::max(hi.y, y), hi.z = std::max(hi.z, z);
	}
	void add(const Bounds& b)
	{
		if (b.empty())
			return;
		add(b.lo.x, b.lo.y, b.lo.z);
		add(b.hi.x, b.hi.y, b.hi.z);
	}
};

inline void checkShapeSize(const std::string& what, size_t vertices, size_t triangles)
{
	if (vertices > kMaxShapeVertices || triangles > kMaxShapeTriangles)
		throw std::length_error(what + " too large: " + std::to_string(vertices) + " vertices, " + std::to_string(triangles) + " triangles");
}

// Triangle order that makes each segment one contiguous index range (segmentOf[t] < segs.size(), in
// triangle order within a segment), with segs filled for it; an empty segment keeps index 0.
inline std::vector<uint32_t> segmentOrder(const std::vector<uint32_t>& segmentOf, std::vector<nifly::BSGeometrySegmentData>& segs)
{
	std::vector<std::vector<uint32_t>> bySeg(segs.size());
	for (uint32_t t = 0; t < segmentOf.size(); ++t)
		bySeg[segmentOf[t]].push_back(t);
	std::vector<uint32_t> order;
	order.reserve(segmentOf.size());
	for (size_t k = 0; k < segs.size(); ++k) {
		if (!bySeg[k].empty()) {
			segs[k].index = static_cast<uint32_t>(order.size() * 3);
			segs[k].numTris = static_cast<uint32_t>(bySeg[k].size());
		}
		order.insert(order.end(), bySeg[k].begin(), bySeg[k].end());
	}
	return order;
}

// A BSMultiBoundNode whose multibound is the box (node space); the node is not added yet.
inline std::unique_ptr<nifly::BSMultiBoundNode> multiBoundNode(nifly::NiHeader& hdr, nifly::BSCPCullingType cull, const Bounds& box)
{
	auto aabb = std::make_unique<nifly::BSMultiBoundAABB>();
	if (!box.empty()) {
		aabb->center = (box.lo + box.hi) / 2;
		aabb->halfExtent = (box.hi - box.lo) / 2;
	} else {
		aabb->center = nifly::Vector3(0.0f, 0.0f, 0.0f);
		aabb->halfExtent = nifly::Vector3(0.0f, 0.0f, 0.0f);
	}
	auto mb = std::make_unique<nifly::BSMultiBound>();
	mb->dataRef.index = hdr.AddBlock(std::move(aabb));
	auto node = std::make_unique<nifly::BSMultiBoundNode>();
	node->flags = 0xE;
	node->cullingMode = cull;
	node->multiBoundRef.index = hdr.AddBlock(std::move(mb));
	return node;
}

}
