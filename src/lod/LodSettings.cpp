#include "LodSettings.h"
#include "util/IntMath.h"

#include <cstring>
#include <format>

namespace lodlite::lod {

std::array<int, 2> LodSettings::chunkOf(const std::array<int, 2>& cell, int level) const
{
	return {swX + floorTo(cell[0] - swX, level), swY + floorTo(cell[1] - swY, level)};
}

bool LodSettings::covers(const std::array<int, 2>& cell) const
{
	return stride <= 0 || (cell[0] >= swX && cell[0] < swX + stride && cell[1] >= swY && cell[1] < swY + stride);
}

std::string lodSettingsPath(std::string_view world) { return std::format("lodsettings\\{}.lod", world); }

std::optional<LodSettings> readLodSettings(const vfs::AssetSource& assets, std::string_view world)
{
	const auto b = assets.read(lodSettingsPath(world));
	if (!b || b->size() < 16)
		return std::nullopt;
	int16_t sw[2];
	int32_t v[3];
	std::memcpy(sw, b->data(), sizeof sw);
	std::memcpy(v, b->data() + 4, sizeof v);
	if (v[0] <= 0 || v[1] <= 0 || v[2] < v[1])
		return std::nullopt;
	return LodSettings{sw[0], sw[1], v[0], v[1], v[2]};
}

}
