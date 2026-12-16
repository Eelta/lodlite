#pragma once
#include "esp/Plugin.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lodlite::esp {

// The active plugins in load order, with the game's runtime FormID scheme:
// full plugins 0x00-0xFD in the top byte, light plugins 0xFE + 12-bit slot.
class LoadOrder {
public:
	struct Entry {
		Plugin plugin;
		uint16_t slot = 0;  // full index, or light index when plugin.isLight()
		std::vector<int> masterEntries;  // entry index per master, -1 when not loaded
	};

	// files: (file name, path) in load order. Unreadable files are skipped and reported.
	// headerOnly(name): plugins that only hold their slot (Plugin::open headerOnly).
	static LoadOrder build(const std::vector<std::pair<std::string, std::filesystem::path>>& files,
		std::vector<std::string>* problems = nullptr, const std::function<bool(std::string_view)>& headerOnly = {});

	size_t size() const { return entries_.size(); }
	const Entry& entry(size_t i) const { return entries_[i]; }
	int find(std::string_view name) const;  // case-insensitive; -1 when absent

	// File-local FormID of entry i to the runtime FormID; 0 when its master is not loaded.
	uint32_t globalize(size_t i, uint32_t local) const;
	// Entry that defines a runtime FormID (its top byte, or light slot); -1 when none does.
	int ownerOf(uint32_t runtimeId) const;

private:
	std::vector<Entry> entries_;
	std::vector<int> fullBySlot_, lightBySlot_;
	std::unordered_map<std::string, int> byName_;  // lower-case
};

}
