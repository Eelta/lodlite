#include "esp/LoadOrder.h"
#include "util/Text.h"

#include <format>

namespace lodlite::esp {

LoadOrder LoadOrder::build(const std::vector<std::pair<std::string, std::filesystem::path>>& files,
	std::vector<std::string>* problems, const std::function<bool(std::string_view)>& headerOnly)
{
	LoadOrder lo;
	uint16_t full = 0, light = 0;
	for (auto& [name, path] : files) {
		if (lo.byName_.contains(lower(name)))
			continue;
		auto p = Plugin::open(path, name, headerOnly && headerOnly(name));
		if (!p) {
			if (problems)
				problems->push_back(std::format("cannot read {}", name));
			continue;
		}
		Entry e{std::move(*p)};
		e.slot = e.plugin.isLight() ? light++ : full++;
		(e.plugin.isLight() ? lo.lightBySlot_ : lo.fullBySlot_).push_back(static_cast<int>(lo.entries_.size()));
		for (auto& m : e.plugin.masters()) {
			int idx = lo.find(m);
			if (idx < 0 && problems)
				problems->push_back(std::format("{}: master {} not loaded", name, m));
			e.masterEntries.push_back(idx);
		}
		lo.byName_.emplace(lower(name), static_cast<int>(lo.entries_.size()));
		lo.entries_.push_back(std::move(e));
	}
	if (problems && full > 0xFD)
		problems->push_back(std::format("{} full plugins, the game allows 253", full));
	if (problems && light > 4096)
		problems->push_back(std::format("{} light plugins, the game allows 4096", light));
	return lo;
}

int LoadOrder::find(std::string_view name) const
{
	auto it = byName_.find(lower(name));
	return it == byName_.end() ? -1 : it->second;
}

int LoadOrder::ownerOf(uint32_t id) const
{
	if ((id >> 24) == 0xFE) {
		const uint32_t slot = (id >> 12) & 0xFFF;
		return slot < lightBySlot_.size() ? lightBySlot_[slot] : -1;
	}
	const uint32_t slot = id >> 24;
	return slot < fullBySlot_.size() ? fullBySlot_[slot] : -1;
}

uint32_t LoadOrder::globalize(size_t i, uint32_t local) const
{
	const Entry& e = entries_[i];
	const size_t top = local >> 24;
	const Entry* owner = &e;
	if (top < e.masterEntries.size()) {
		const int m = e.masterEntries[top];
		if (m < 0)
			return 0;
		owner = &entries_[m];
	}
	if (owner->plugin.isLight()) {
		if (owner->slot >= 4096)
			return 0;
		return 0xFE000000u | (uint32_t(owner->slot) << 12) | (local & 0xFFF);
	}
	if (owner->slot >= 0xFE)
		return 0;
	return (uint32_t(owner->slot) << 24) | (local & 0xFFFFFF);
}

}
