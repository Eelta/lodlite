#include "Cli.h"

#include "Nif.h"

#include <print>

namespace lodlite::cli {

// Vertex data of the shapes whose name contains --world (diagnostics; reuses that option).
int nifmesh(const Args& a)
{
	auto bytes = readAny(a);
	auto meshes = bytes ? nif::readMeshes(*bytes) : std::nullopt;
	if (!meshes) {
		std::println("{}: not found or not a readable NIF", a.target);
		return 1;
	}
	const std::string filter = a.world == "Tamriel" ? "" : a.world;
	for (auto& m : *meshes) {
		if (m.name.find(filter) == std::string::npos)
			continue;
		std::println("shape '{}' {} verts {} tris diffuse={} f1=0x{:08X} f2=0x{:08X}", m.name, m.positions.size(), m.triangles.size(),
			m.material.textures[0], m.material.flags1, m.material.flags2);
		for (size_t i = 0; i < m.positions.size() && i < static_cast<size_t>(a.size ? a.size : 64); ++i) {
			auto& p = m.positions[i];
			std::print("  v{} p=({:.1f},{:.1f},{:.1f})", i, p[0], p[1], p[2]);
			if (!m.normals.empty())
				std::print(" n=({:.2f},{:.2f},{:.2f})", m.normals[i][0], m.normals[i][1], m.normals[i][2]);
			if (!m.uvs.empty())
				std::print(" uv=({:.4f},{:.4f})", m.uvs[i][0], m.uvs[i][1]);
			if (!m.colors.empty())
				std::print(" c=({:.2f},{:.2f},{:.2f},{:.2f})", m.colors[i][0], m.colors[i][1], m.colors[i][2], m.colors[i][3]);
			std::println("");
		}
		for (size_t i = 0; i < m.triangles.size() && i < static_cast<size_t>(a.size ? a.size : 32); ++i)
			std::print(" [{} {} {}]", m.triangles[i][0], m.triangles[i][1], m.triangles[i][2]);
		std::println("");
	}
	return 0;
}

}
