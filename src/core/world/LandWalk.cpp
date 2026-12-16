#include "world/LandWalk.h"

#include <optional>

namespace lodlite::world {

using namespace esp;

void walkWorldLand(const LoadOrder& lo, size_t idx, uint32_t worldId, const LandVisitor& visit)
{
	std::optional<std::array<int, 2>> cell;  // the CELL a LAND belongs to (none after a deleted one)
	lo.entry(idx).plugin.walk([](Sig label) { return label == sig("WRLD"); }, [&](const RecordView& r, const WalkContext& ctx) {
		if (r.type == sig("WRLD")) {
			if (visit.world && lo.globalize(idx, r.formId) == worldId)
				visit.world(r);
			return;
		}
		if (!ctx.world || lo.globalize(idx, ctx.world) != worldId)
			return;
		if (r.type == sig("CELL")) {
			cell.reset();
			if (r.flags & RecFlag::Deleted)
				return;
			forEachField(r.data(), [&](Sig t, std::span<const uint8_t> f) {
				if (t == sig("XCLC") && f.size() >= 8)
					cell = std::array<int, 2>{rd<int32_t>(f, 0), rd<int32_t>(f, 4)};
			});
			if (cell && visit.cell)
				visit.cell(r, *cell);
		} else if (r.type == sig("LAND") && cell && !(r.flags & RecFlag::Deleted) && visit.land)
			visit.land(r, *cell);
	});
}

}
