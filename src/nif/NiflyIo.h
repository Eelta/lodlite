#pragma once
// nifly to and from memory, shared by the nif module's sources (internal: it includes nifly).
#include <NifFile.hpp>

#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace lodlite::nif {

// Zero-allocation header check before passing untrusted mod NIF bytes to nifly::NifFile::Load.
// nifly resizes vectors directly from header counts (numBlocks, numBlockTypes, numStrings, etc.)
// without checking against stream length, so a corrupt NIF can trigger a multi-GB allocation.
inline bool validNifHeader(const std::vector<uint8_t>& bytes)
{
	if (bytes.size() < 32)
		return false;
	const uint8_t* data = bytes.data();
	const size_t n = bytes.size();
	size_t nl = 0;
	while (nl < n && nl < 128 && data[nl] != '\n')
		++nl;
	if (nl >= n || nl >= 128 || nl < 20)
		return false;
	const std::string_view line(reinterpret_cast<const char*>(data), nl);
	if (line.rfind("Gamebryo File Format", 0) != 0 && line.rfind("NetImmerse File Format", 0) != 0)
		return false;

	size_t off = nl + 1;
	auto rd32 = [&](uint32_t& out) {
		if (n - off < 4) return false;
		std::memcpy(&out, data + off, 4);
		off += 4;
		return true;
	};
	auto rd16 = [&](uint16_t& out) {
		if (n - off < 2) return false;
		std::memcpy(&out, data + off, 2);
		off += 2;
		return true;
	};
	auto rd8 = [&](uint8_t& out) {
		if (n - off < 1) return false;
		out = data[off++];
		return true;
	};
	auto skipShortStr = [&]() {
		uint8_t len = 0;
		if (!rd8(len) || size_t(len) > n - off) return false;
		off += len;
		return true;
	};
	auto skipSizedStr = [&]() {
		uint32_t len = 0;
		if (!rd32(len) || size_t(len) > n - off) return false;
		off += len;
		return true;
	};

	uint32_t vfile = 0;
	if (!rd32(vfile))
		return false;
	// Only validate modern Gamebryo NIFs (>= 20.0.0.3); older formats are not valid Skyrim meshes.
	if (vfile < 0x14000003u || vfile > 0x1E020000u)
		return false;
	uint8_t endian = 0;
	if (!rd8(endian) || endian != 1)
		return false;
	uint32_t vuser = 0, numBlocks = 0;
	if (!rd32(vuser) || !rd32(numBlocks))
		return false;
	if (numBlocks == 0 || numBlocks > 200000u || size_t(numBlocks) * 2 > n - off)
		return false;

	const bool isBethesda = (vfile == 0x14020007u && vuser >= 11u) || (vfile == 0x14000005u && vuser == 11u);
	if (isBethesda) {
		uint32_t vstream = 0;
		if (!rd32(vstream))
			return false;
		if (!skipShortStr())
			return false;
		if (vstream > 130u) {
			uint32_t unk = 0;
			if (!rd32(unk))
				return false;
		}
		if (!skipShortStr() || !skipShortStr())
			return false;
		if (vstream == 130u && !skipShortStr())
			return false;
	}

	uint16_t numBlockTypes = 0;
	if (!rd16(numBlockTypes) || size_t(numBlockTypes) * 4 > n - off)
		return false;
	for (uint16_t i = 0; i < numBlockTypes; ++i)
		if (!skipSizedStr())
			return false;

	if (size_t(numBlocks) * 2 > n - off)
		return false;
	off += size_t(numBlocks) * 2;

	if (vfile >= 0x14020005u) {
		if (size_t(numBlocks) * 4 > n - off)
			return false;
		size_t totalBlockBytes = 0;
		for (uint32_t i = 0; i < numBlocks; ++i) {
			uint32_t sz = 0;
			rd32(sz);
			if (sz > n || totalBlockBytes > n - sz)
				return false;
			totalBlockBytes += sz;
		}
	}

	if (vfile >= 0x14010001u) {
		uint32_t numStrings = 0, maxStringLen = 0;
		if (!rd32(numStrings) || !rd32(maxStringLen))
			return false;
		if (maxStringLen > n || size_t(numStrings) * 4 > n - off)
			return false;
		for (uint32_t i = 0; i < numStrings; ++i)
			if (!skipSizedStr())
				return false;
	}

	uint32_t numGroups = 0;
	if (!rd32(numGroups) || size_t(numGroups) * 4 > n - off)
		return false;
	return true;
}

inline bool load(const std::vector<uint8_t>& bytes, nifly::NifFile& nif)
{
	if (!validNifHeader(bytes))
		return false;
	try {
		std::istringstream in(std::string(bytes.begin(), bytes.end()), std::ios::binary);
		return nif.Load(in) == 0;
	} catch (...) {
		return false;
	}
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
