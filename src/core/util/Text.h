#pragma once
// ASCII case folding for plugin, model and texture names (the engine compares them case-blind).
// vfs::normalizePath also drops a leading '\\' and "data\\"; lowerPath only folds case and slashes.
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace lodlite {

inline char lowerChar(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

inline char lowerPathChar(char c) { return c == '/' ? '\\' : lowerChar(c); }

inline std::string lower(std::string_view s)
{
	std::string r(s);
	for (auto& c : r)
		c = lowerChar(c);
	return r;
}

// Lowercase with '/' -> '\\', nothing stripped (suffix and folder-boundary matches keep a leading '\\').
inline std::string lowerPath(std::string_view s)
{
	std::string r(s);
	for (auto& c : r)
		c = lowerPathChar(c);
	return r;
}

inline bool iequals(std::string_view a, std::string_view b)
{
	return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return lowerChar(x) == lowerChar(y); });
}

// Paths compare case- and slash-blind, as the engine resolves them.
inline bool iequalsPath(std::string_view a, std::string_view b)
{
	return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return lowerPathChar(x) == lowerPathChar(y); });
}

// File name without folder or extension (either slash).
inline std::string_view fileStem(std::string_view p)
{
	p = p.substr(p.find_last_of("\\/") + 1);  // npos + 1 = 0: no folder
	if (const size_t dot = p.rfind('.'); dot != std::string_view::npos)
		p = p.substr(0, dot);
	return p;
}

// Fields between separators, each trimmed of spaces and '\r' (CRLF files).
inline std::vector<std::string> splitTrimmed(std::string_view line, char sep)
{
	std::vector<std::string> out;
	for (size_t p = 0;;) {
		const size_t q = line.find(sep, p);
		std::string_view f = line.substr(p, q == std::string_view::npos ? std::string_view::npos : q - p);
		while (!f.empty() && (f.front() == ' ' || f.front() == '\r'))
			f.remove_prefix(1);
		while (!f.empty() && (f.back() == ' ' || f.back() == '\r'))
			f.remove_suffix(1);
		out.emplace_back(f);
		if (q == std::string_view::npos)
			return out;
		p = q + 1;
	}
}

}
