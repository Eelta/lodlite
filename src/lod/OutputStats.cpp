#include "OutputStats.h"
#include "util/Files.h"
#include "util/Parallel.h"
#include "util/Text.h"

#include "ObjectChunk.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <stdexcept>

namespace lodlite::lod {

namespace fs = std::filesystem;

namespace {
	constexpr size_t kMaxProblemLines = 200;

	struct FileResult {
		std::string rel;                      // UTF-8, '/' separated
		std::optional<ChunkName> chunk;       // meshes/terrain/<world>/objects/<chunk>.bto
		std::string folder;                   // other files: their folder, two deep ("." at the top)
		size_t bytes = 0;
		std::optional<nif::ObjectLodInfo> info;
		std::vector<std::string> problems;
	};

	FileResult inspect(const fs::directory_entry& e, const fs::path& dir)
	{
		FileResult r;
		const fs::path rel = e.path().lexically_relative(dir);
		r.rel = fromU8(rel.generic_u8string());
		std::vector<std::string> parts;
		for (auto& p : rel)
			parts.push_back(lower(fromU8(p.generic_u8string())));
		std::error_code ec;
		r.bytes = e.file_size(ec);
		if (ec) {
			r.problems.push_back("cannot read: " + ec.message());
			return r;
		}
		if (parts.size() == 5 && parts[0] == "meshes" && parts[1] == "terrain" && parts[3] == "objects") {
			r.chunk = parseChunkFileName(parts[4]);
			if (!r.chunk && parts[4].ends_with(".bto"))
				r.problems.push_back("not a chunk name (the game ignores it)");
			else if (r.chunk && r.chunk->world != parts[2])
				r.problems.push_back("world name not its folder's (the game ignores it)");
		}
		if (!r.chunk) {
			r.folder = parts.size() == 1 ? "." : parts.size() == 2 ? parts[0] : parts[0] + "/" + parts[1];
			return r;
		}
		std::vector<uint8_t> bytes(r.bytes);
		std::ifstream in(e.path(), std::ios::binary);
		in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		r.info = in ? nif::inspectObjectLod(bytes) : std::nullopt;
		if (!r.info)
			r.problems.push_back("cannot parse");
		else
			std::ranges::move(checkObjectLodChunk(*r.info, *r.chunk), std::back_inserter(r.problems));
		return r;
	}
}

OutputStats outputStats(const fs::path& dir)
{
	if (!fs::is_directory(dir))
		throw std::runtime_error("not a folder: " + fromU8(dir.generic_u8string()));
	std::vector<fs::directory_entry> entries;
	std::error_code ec;
	for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
		if (it->is_regular_file())
			entries.push_back(*it);
	if (ec)
		throw std::runtime_error(std::format("cannot read {}: {}", fromU8(dir.generic_u8string()), ec.message()));
	std::ranges::sort(entries, {}, &fs::directory_entry::path);

	std::vector<FileResult> results(entries.size());
	parallelFor(entries.size(), 0, [&](size_t i) { results[i] = inspect(entries[i], dir); });

	struct Level {
		size_t files = 0, bytes = 0, shapes = 0, vertices = 0, triangles = 0;
		std::map<std::string, size_t> names;
	};
	std::map<std::string, std::map<int, Level>> worlds;
	std::map<std::string, std::pair<size_t, size_t>> other;  // folder -> files, bytes
	nlohmann::json chunks = nlohmann::json::object();          // chunk file -> [vertices, triangles]
	nlohmann::json problems = nlohmann::json::array();
	size_t problemCount = 0;
	for (auto& r : results) {
		for (auto& p : r.problems)
			if (++problemCount <= kMaxProblemLines)
				problems.push_back(r.rel + ": " + p);
		if (!r.chunk) {
			auto& [files, bytes] = other[r.folder];
			++files, bytes += r.bytes;
			continue;
		}
		auto& lv = worlds[lower(r.chunk->world)][r.chunk->level];
		++lv.files, lv.bytes += r.bytes;
		size_t vertices = 0, triangles = 0;
		if (r.info)
			for (auto& s : r.info->shapes) {
				vertices += s.vertices, triangles += s.triangles;
				++lv.shapes;
				++lv.names[lower(s.name)];
			}
		lv.vertices += vertices, lv.triangles += triangles;
		chunks[lower(r.rel)] = {vertices, triangles};
	}
	nlohmann::json jw = nlohmann::json::object(), jo = nlohmann::json::object();
	for (auto& [w, levels] : worlds)
		for (auto& [level, lv] : levels)
			jw[w][std::to_string(level)] = {{"files", lv.files}, {"bytes", lv.bytes}, {"shapes", lv.shapes}, {"vertices", lv.vertices}, {"triangles", lv.triangles}, {"names", lv.names}};
	for (auto& [folder, fb] : other)
		jo[folder] = {{"files", fb.first}, {"bytes", fb.second}};
	OutputStats out;
	out.worlds = worlds.size();
	out.problems = problemCount;
	out.json = nlohmann::json{{"worlds", jw}, {"other", jo}, {"chunks", chunks}, {"problemCount", problemCount}, {"problems", problems}}.dump(2) + "\n";
	return out;
}

}
