#include "OcclusionTree.h"

#include <algorithm>
#include <bit>

namespace lodlite::lod {

std::optional<TvdtLayout> TvdtLayout::of(const LodSettings& settings)
{
	const int stride = settings.stride;
	if (stride < 4 || stride > kMaxStride || !std::has_single_bit(unsigned(stride)))
		return std::nullopt;
	TvdtLayout l;
	l.top_ = std::countr_zero(unsigned(stride)) - 2;
	return l;
}

size_t TvdtLayout::byteCount() const
{
	return std::max(kMinBytes, (nodes() + 31) / 32 * 4);
}

size_t TvdtLayout::nodeBit(int level, int x, int y) const
{
	// Down from the root: each step skips the node itself and the subtrees of the children before
	// the one holding (x, y).
	const int bx = x << level, by = y << level;
	size_t bit = 0;
	for (int h = top_; h > level; --h) {
		const int k = h - 1;
		const int child = ((bx >> k) & 1) << 1 | ((by >> k) & 1);
		bit += 1 + child * subtree(h - 1);
	}
	return bit;
}

namespace {

	// The subtree of height h whose node is at bit: counts into s, returns the node's bit.
	bool walk(std::span<const uint8_t> tvdt, size_t bit, int h, TvdtSummary& s)
	{
		const bool set = tvdtBit(tvdt, bit);
		s.visibleNodes += set;
		if (h == 0) {
			s.visibleBlocks += set;
			return set;
		}
		bool any = false;
		for (size_t c = 0; c < 4; ++c)
			any |= walk(tvdt, bit + 1 + c * TvdtLayout::subtree(h - 1), h - 1, s);
		s.parentMismatch += set != any;
		return set;
	}

}

TvdtSummary summarizeTvdt(const TvdtLayout& layout, std::span<const uint8_t> tvdt)
{
	TvdtSummary s;
	s.sizeOk = tvdt.size() == layout.byteCount();
	walk(tvdt, 0, layout.topLevel(), s);
	for (size_t b = layout.nodes(); b < tvdt.size() * 8; ++b)
		s.bitsPastTree += tvdtBit(tvdt, b);
	return s;
}

}
