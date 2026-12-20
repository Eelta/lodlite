#include "TreeAtlas.h"
#include "ImageIo.h"
#include "util/Files.h"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace lodlite::lod {

TreeAtlas TreeAtlas::pack(const std::vector<const TreeImpostor*>& trees, uint32_t width, uint32_t maxHeight)
{
	struct Item {
		const TreeImpostor* tree;
		size_t view;
		uint32_t w, h, x = 0, y = 0;
	};
	std::vector<Item> items;
	for (auto* t : trees)
		for (size_t v = 0; v < t->views.size(); ++v)
			items.push_back({t, v, t->views[v].color.width, t->views[v].color.height});
	std::ranges::stable_sort(items, [](const Item& a, const Item& b) { return a.h > b.h; });

	uint32_t x = 0, y = 0, shelf = 0;
	for (auto& it : items) {
		if (it.w > width)
			throw std::runtime_error("tree atlas: a view is wider than the atlas");
		if (x + it.w > width) {
			y += shelf;
			x = shelf = 0;
		}
		it.x = x, it.y = y;
		x += it.w;
		shelf = std::max(shelf, it.h);
	}
	const uint32_t used = y + shelf;
	const uint32_t height = std::max(4u, std::bit_ceil(used));
	if (height > maxHeight)
		throw std::runtime_error(std::format("tree atlas: {} trees need {}x{} pixels, more than {}", trees.size(), width, used, maxHeight));

	TreeAtlas a;
	a.color_ = render::Image(width, height);
	a.normal_ = render::Image(width, height);
	for (auto& r : a.normal_.rgba)
		r = 0;
	for (auto& it : items) {
		const auto& v = it.tree->views[it.view];
		for (uint32_t row = 0; row < it.h; ++row) {
			std::copy_n(v.color.at(0, row), size_t(it.w) * 4, a.color_.at(it.x, it.y + row));
			const uint8_t* s = v.normal.at(0, row);
			uint8_t* d = a.normal_.at(it.x, it.y + row);
			for (uint32_t px = 0; px < it.w; ++px, s += 4, d += 4) {
				d[0] = s[0];
				d[1] = static_cast<uint8_t>(255 - s[1]);  // baked: y up; LOD normal maps: green down
				d[2] = s[2];
				d[3] = 255;
			}
		}
		auto& rects = a.rects_[it.tree];
		rects.resize(it.tree->views.size());
		rects[it.view] = {float(it.x) / width, float(it.y) / height, float(it.x + it.w) / width, float(it.y + it.h) / height};
	}
	return a;
}

const AtlasRect* TreeAtlas::rect(const TreeImpostor& tree, size_t view) const
{
	auto it = rects_.find(&tree);
	return it == rects_.end() || view >= it->second.size() ? nullptr : &it->second[view];
}

void TreeAtlas::write(const std::filesystem::path& ddsFile, render::Gpu* gpu) const
{
	render::saveDds(color_, ddsFile, {render::DdsFormat::BC7, 0.5f, true}, gpu);
	auto n = ddsFile;
	n.replace_filename(u8path(pathU8(ddsFile.stem()) + "_n.dds"));
	render::saveDds(normal_, n, {render::DdsFormat::BC7}, gpu);
}

}
