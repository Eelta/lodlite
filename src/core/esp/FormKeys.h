#pragma once
// FormIDs as keys that survive load-order changes. A runtime FormID carries its defining
// plugin's slot, which shifts whenever plugins are added, removed or reordered; a FormKey is
// that plugin's file name with the ID inside it. Input hashes and manifests use these, so a
// load-order change rebuilds only what it changes.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lodlite::esp {

class LoadOrder;

class FormKeys {
public:
	FormKeys() = default;
	explicit FormKeys(const LoadOrder& lo);

	// 0 for an ID whose plugin slot is not loaded.
	uint64_t of(uint32_t runtimeId) const;

	// The defining plugin's file name and the ID inside it (light plugins: 12 bits), as the game
	// looks a form up (TESDataHandler::LookupForm). Empty for an ID whose slot is not loaded.
	struct Name {
		std::string_view plugin;
		uint32_t local = 0;
	};
	std::optional<Name> name(uint32_t runtimeId) const;

private:
	std::vector<uint64_t> full_, light_;  // per slot: hash of the defining plugin's lower-case file name
	std::vector<std::string> fullNames_, lightNames_;  // per slot: the file name
};

}
