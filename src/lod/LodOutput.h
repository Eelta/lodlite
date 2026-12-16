#pragma once
// lodlite's own output folders and the inputs a build reads.
// An output read back as an input hides the files it replaced (vanilla .bto files: worlds dropped
// from the build), so every command that reads the load order opens it through openInputs, which
// leaves out every folder lodlite has written to, wherever it is and whatever it is called.
#include "esp/LoadOrder.h"
#include "vfs/Mo2Instance.h"

#include <filesystem>
#include <string>
#include <vector>

namespace lodlite::lod {

// Marks a folder as lodlite output (lodlite\output). Every command that writes an output folder
// calls it before it opens its inputs.
void markLodOutput(const std::filesystem::path& dir);
// A marked folder, or one with lodlite\worlds (outputs written before the marker).
bool isLodOutput(const std::filesystem::path& dir);

// MO2's view without lodlite's outputs (isLodOutput) and without alsoSkip (another generator's
// output a check compares against, pbrcheck's PGLite Output). A folder is left out whole, so a
// marked overwrite hides every other file in it too: leftOut lists the folders, for the log.
vfs::Mo2Instance openInputs(const std::filesystem::path& instance, const std::string& profile, const std::filesystem::path& alsoSkip = {},
	std::vector<std::filesystem::path>* leftOut = nullptr, const vfs::Mo2Overrides& overrides = {});

// The load order a build reads: generated LOD plugins (DynDOLOD, Occlusion, lodlite) header-only,
// so their records never feed the LOD (also the lodlite.esp an older build wrote, until it is deleted).
esp::LoadOrder loadInputOrder(const std::vector<std::pair<std::string, std::filesystem::path>>& files, std::vector<std::string>* problems = nullptr);

}
