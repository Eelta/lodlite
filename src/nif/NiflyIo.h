#pragma once
// nifly to and from memory, shared by the nif module's sources (internal: it includes nifly).
#include <NifFile.hpp>

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace lodlite::nif {

inline bool load(const std::vector<uint8_t>& bytes, nifly::NifFile& nif)
{
	std::istringstream in(std::string(bytes.begin(), bytes.end()), std::ios::binary);
	return nif.Load(in) == 0;
}

// The file as built: writers set bounds themselves, so nifly's optimize pass stays off.
inline std::vector<uint8_t> save(nifly::NifFile& nif)
{
	std::ostringstream o(std::ios::binary);
	nifly::NifSaveOptions opt;
	opt.optimize = false;
	nif.Save(o, opt);
	const std::string s = o.str();
	return {s.begin(), s.end()};
}

}
