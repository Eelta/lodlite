#pragma once
// A build's output as the regression harness sees it (tools\regress.py, lodlite_cli outstats):
// per world and level the object chunks' files, bytes, shapes, vertices and triangles and shape
// names; per chunk file its vertices and triangles; every chunk checked against what the engine expects (checkObjectLodChunk); the other
// output files by folder.
#include <filesystem>
#include <string>

namespace lodlite::lod {

struct OutputStats {
	std::string json;  // {"worlds": {w: {level: {...}}}, "other": {...}, "chunks": {file: [v, t]}, "problemCount": n, "problems": [...]}
	size_t worlds = 0, problems = 0;
};
// Throws std::runtime_error when dir cannot be read.
OutputStats outputStats(const std::filesystem::path& dir);

}
