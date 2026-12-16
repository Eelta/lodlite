#pragma once
// How a cell's TVDT (world/Occlusion) maps to the world's LOD tree (LodSettings: root = stride
// cells per side from the south-west cell; level 0 = 4-cell blocks). One bit per node, set when
// the node can be seen from the cell; pre-order from bit 0 of byte 0 (least significant bit
// first): a node, then its four children's subtrees in Z order with the Y bit lowest
// (child = xBit << 1 | yBit). Verified via `occlusion`: in every world of DynDOLOD's
// Occlusion.esp and of Skyrim.esm each node equals the OR of its children under this order
// (post-order after 6 lead bits, as AnvilLOD reads it: 482k mismatches in Tamriel alone). The
// field is whole 32-bit words and never shorter than a 256-cell grid's 684 bytes.
#include "LodSettings.h"

#include <cstdint>
#include <optional>
#include <span>

namespace lodlite::lod {

class TvdtLayout {
public:
	static constexpr int kMaxStride = 1024;           // larger: not a tree the game builds (and 4^9 nodes per cell to read)
	static constexpr size_t kMinBytes = 684;          // a 256-cell grid: what the game's own cells carry

	// nullopt unless the stride is a power of two from 4 to kMaxStride cells.
	static std::optional<TvdtLayout> of(const LodSettings& settings);

	int stride() const { return 4 << top_; }
	int topLevel() const { return top_; }                       // level of the root (0: 4-cell blocks)
	int side(int level) const { return 1 << (top_ - level); }   // nodes per side at a level
	size_t nodes() const { return subtree(top_); }
	size_t byteCount() const;
	// Bit of the node at (x, y) of a level, counted from the south-west corner of the tree.
	size_t nodeBit(int level, int x, int y) const;

	static size_t subtree(int height) { return ((size_t(1) << (2 * (height + 1))) - 1) / 3; }

private:
	int top_ = 0;
};

inline bool tvdtBit(std::span<const uint8_t> bytes, size_t bit) { return bit / 8 < bytes.size() && (bytes[bit / 8] >> (bit % 8) & 1); }
inline void setTvdtBit(std::span<uint8_t> bytes, size_t bit) { bytes[bit / 8] |= uint8_t(1u << (bit % 8)); }

// What one cell's TVDT says, read with a layout.
struct TvdtSummary {
	size_t visibleBlocks = 0;   // level-0 nodes set
	size_t visibleNodes = 0;    // nodes set, all levels
	size_t parentMismatch = 0;  // nodes whose bit is not the OR of their children's
	size_t bitsPastTree = 0;    // bits set after the last node
	bool sizeOk = false;        // byteCount() bytes
};
TvdtSummary summarizeTvdt(const TvdtLayout& layout, std::span<const uint8_t> tvdt);

}
