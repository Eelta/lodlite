#include "Cli.h"

#include "Nif.h"
#include "PbrPatcher.h"
#include "vfs/Mo2Assets.h"
#include "vfs/Mo2Instance.h"

#include <map>
#include <ostream>
#include <print>
#include <ranges>
#include <tuple>

namespace lodlite::cli {

// The TruePBR matcher (lod/PbrPatcher) against meshes PGPatcher wrote: each mesh below
// <compare>\meshes is read again from the load order without that folder, patched by our
// rules, and its shapes' texture slots compared with PGPatcher's copy.
int pbrCheck(const Args& a)
{
	auto mo2 = openInputs(a, a.compare);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	const auto pbr = lod::PbrPatcher::forPGLite(assets);
	if (!pbr) {
		std::println("PGLite (TruePBR) is not active in this profile");
		return 1;
	}
	std::ofstream report;
	if (!a.report.empty())
		report = createFile(a.report);
	size_t meshes = 0, shapes = 0, same = 0, slot01 = 0, missing = 0, deletedOk = 0, unreadable = 0;
	const std::string filter = vfs::normalizePath(a.target);
	const fs::path root = a.compare / "meshes";
	for (auto& e : fs::recursive_directory_iterator(root)) {
		const std::string path = vfs::normalizePath(fromU8(fs::relative(e.path(), a.compare).u8string()));
		if (!e.is_regular_file() || !path.ends_with(".nif"))
			continue;
		if (!filter.empty() && path.find(filter) == std::string::npos)
			continue;
		if (a.size && meshes >= static_cast<size_t>(a.size))
			break;
		auto theirs = nif::readMeshes(readFile(e.path()));
		auto bytes = assets.read(path);
		auto ours = bytes ? nif::readMeshes(*bytes) : std::nullopt;
		if (!theirs || !ours) {
			++unreadable;
			continue;
		}
		++meshes;
		const size_t before = ours->size();
		pbr->apply(*ours, path);
		// Shapes by name, in order (names repeat).
		std::multimap<std::string, const nif::Mesh*> theirByName;
		for (auto& m : *theirs)
			theirByName.emplace(m.name, &m);
		for (auto& m : *ours) {
			++shapes;
			// Same-named shapes pair in order, unless one of them has our textures.
			auto [lo, hi] = theirByName.equal_range(m.name);
			auto it = lo == hi ? theirByName.end() : lo;
			for (auto j = lo; j != hi; ++j)
				if (vfs::normalizePath(j->second->material.textures[0]) == vfs::normalizePath(m.material.textures[0])
					&& vfs::normalizePath(j->second->material.textures[1]) == vfs::normalizePath(m.material.textures[1])) {
					it = j;
					break;
				}
			if (it == theirByName.end()) {
				++missing;
				if (report.is_open())
					std::println(report, "{}\t{}\tours only", path, m.name);
				continue;
			}
			const auto& t = it->second->material.textures;
			theirByName.erase(it);
			bool all = true, first2 = true;
			for (size_t i = 0; i < 9; ++i) {
				const bool eq = vfs::normalizePath(m.material.textures[i]) == vfs::normalizePath(t[i]);
				all &= eq;
				if (i < 2)
					first2 &= eq;
			}
			same += all;
			slot01 += first2;
			if (!first2 && report.is_open())
				std::println(report, "{}\t{}\tours {} | {}\ttheirs {} | {}", path, m.name, m.material.textures[0], m.material.textures[1], t[0], t[1]);
		}
		deletedOk += before - ours->size();
		for (auto& [n, m] : theirByName)
			if (report.is_open())
				std::println(report, "{}\t{}\ttheirs only", path, n);
	}
	std::println("{} meshes ({} unreadable), {} shapes after our patch ({} deleted by configs): diffuse+normal agree {} ({:.1f}%), all 9 slots {} ({:.1f}%), shape not in theirs {}",
		meshes, unreadable, shapes, deletedOk, slot01, 100.0 * slot01 / std::max<size_t>(shapes, 1), same, 100.0 * same / std::max<size_t>(shapes, 1), missing);
	if (report.is_open())
		finishFile(report, a.report);
	std::println("configs: {} files, {} entries", pbr->configs(), pbr->entries());
	return 0;
}

}
