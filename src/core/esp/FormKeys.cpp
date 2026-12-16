#include "esp/FormKeys.h"
#include "util/Text.h"

#include "esp/LoadOrder.h"
#include "util/Hash.h"

#include <string>

namespace lodlite::esp {

FormKeys::FormKeys(const LoadOrder& lo)
{
	for (size_t i = 0; i < lo.size(); ++i) {
		const auto& e = lo.entry(i);
		std::string name(e.plugin.name());
		auto& names = e.plugin.isLight() ? lightNames_ : fullNames_;
		if (names.size() <= e.slot)
			names.resize(e.slot + size_t{1});
		names[e.slot] = name;
		name = lower(name);
		auto& slots = e.plugin.isLight() ? light_ : full_;
		if (slots.size() <= e.slot)
			slots.resize(e.slot + size_t{1});
		slots[e.slot] = Fnv{}.str(name).h;
	}
}

uint64_t FormKeys::of(uint32_t id) const
{
	const bool light = (id >> 24) == 0xFE;
	const uint32_t slot = light ? (id >> 12) & 0xFFF : id >> 24;
	const auto& slots = light ? light_ : full_;
	if (slot >= slots.size() || !slots[slot])
		return 0;
	return Fnv{slots[slot]}.add(light ? id & 0xFFFu : id & 0xFFFFFFu).h;
}

std::optional<FormKeys::Name> FormKeys::name(uint32_t id) const
{
	const bool light = (id >> 24) == 0xFE;
	const uint32_t slot = light ? (id >> 12) & 0xFFF : id >> 24;
	const auto& names = light ? lightNames_ : fullNames_;
	if (slot >= names.size() || names[slot].empty())
		return std::nullopt;
	return Name{names[slot], light ? id & 0xFFFu : id & 0xFFFFFFu};
}

}
