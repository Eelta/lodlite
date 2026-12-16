#pragma once
// Skyrim SE / LE archive (BSA v104 zlib, v105 LZ4 frame). Read-only.
#include "util/MappedFile.h"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lodlite::vfs {

class Bsa {
public:
	static std::optional<Bsa> open(const std::filesystem::path& path);

	const std::string& name() const { return name_; }
	bool contains(const std::string& normalized) const { return files_.contains(normalized); }
	std::optional<std::vector<uint8_t>> read(const std::string& normalized) const;
	size_t fileCount() const { return files_.size(); }
	template <class Fn>
	void forEachName(Fn&& fn) const
	{
		for (auto& [name, e] : files_)
			fn(name);
	}

private:
	struct Entry {
		uint32_t offset;
		uint32_t size;
		bool compressed;
	};
	std::string name_;
	MappedFile file_;
	uint32_t version_ = 0;
	bool embedNames_ = false;
	std::unordered_map<std::string, Entry> files_;
};

}
