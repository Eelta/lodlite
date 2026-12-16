#pragma once
// Integer rounding toward minus infinity (cell and chunk coordinates go negative).

namespace lodlite {

constexpr int floorDiv(int v, int d) { return (v >= 0 ? v : v - d + 1) / d; }
constexpr int floorTo(int v, int step) { return floorDiv(v, step) * step; }

}
