#include "world/Occlusion.h"

#include <unordered_map>

namespace lodlite::world {

std::vector<WorldOcclusion> readOcclusion(const esp::Plugin& plugin)
{
	using esp::sig;
	std::vector<WorldOcclusion> worlds;
	std::unordered_map<uint32_t, size_t> index;  // file-local WRLD id -> worlds
	auto worldOf = [&](uint32_t id) -> WorldOcclusion& {
		auto [it, added] = index.try_emplace(id, worlds.size());
		if (added) {
			const size_t top = id >> 24;
			worlds.push_back(WorldOcclusion{.plugin = top < plugin.masters().size() ? plugin.masters()[top] : plugin.name(), .objectId = id & 0xFFFFFF});
		}
		return worlds[it->second];
	};
	plugin.walk([](esp::Sig label) { return label == sig("WRLD"); }, [&](const esp::RecordView& r, const esp::WalkContext& ctx) {
		if (r.type == sig("WRLD")) {
			esp::forEachField(r.data(), [&](esp::Sig t, std::span<const uint8_t> f) {
				if (t == sig("EDID"))
					worldOf(r.formId).editorId = std::string(esp::zstr(f));
			});
			return;
		}
		if (r.type != sig("CELL") || !ctx.world)
			return;
		CellOcclusion c;
		bool exterior = false;
		esp::forEachField(r.data(), [&](esp::Sig t, std::span<const uint8_t> f) {
			if (t == sig("XCLC") && f.size() >= 8) {
				c.x = esp::rd<int32_t>(f, 0), c.y = esp::rd<int32_t>(f, 4);
				exterior = true;
			} else if (t == sig("TVDT"))
				c.tvdt.assign(f.begin(), f.end());
			else if (t == sig("MHDT"))
				c.mhdt.assign(f.begin(), f.end());
		});
		if (exterior && (!c.tvdt.empty() || !c.mhdt.empty()))
			worldOf(ctx.world).cells.push_back(std::move(c));
	});
	return worlds;
}

}
