#include "OcclusionCompute.h"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <format>
#include <stdexcept>

namespace lodlite::lod {

namespace {

	// Every point of every triangle at about spacing apart (so a large face reaches every sample it crosses).
	template <class F>
	void forEachSurfacePoint(const OcclusionSurface& s, float spacing, F&& f)
	{
		for (const auto& t : s.triangles) {
			const auto& a = s.positions[t[0]];
			const auto& b = s.positions[t[1]];
			const auto& c = s.positions[t[2]];
			const float edge = std::max({std::hypot(b[0] - a[0], b[1] - a[1]), std::hypot(c[0] - a[0], c[1] - a[1]), std::hypot(c[0] - b[0], c[1] - b[1])});
			const int n = std::max(1, int(std::ceil(edge / spacing)));
			for (int i = 0; i <= n; ++i)
				for (int j = 0; i + j <= n; ++j) {
					const float u = float(i) / n, v = float(j) / n;
					f(a[0] + (b[0] - a[0]) * u + (c[0] - a[0]) * v, a[1] + (b[1] - a[1]) * u + (c[1] - a[1]) * v, a[2] + (b[2] - a[2]) * u + (c[2] - a[2]) * v);
				}
		}
	}

}

OcclusionGrid OcclusionGrid::fromTerrain(const world::Terrain& terrain, const std::array<int, 4>& cells, int samplesPerCell, std::optional<float> noLandHeight,
	std::span<const std::vector<OcclusionSurface>> terrainLod, bool terrainLodWater)
{
	constexpr int vertsPerCell = world::Terrain::kGrid - 1;
	if (samplesPerCell < 1 || samplesPerCell > vertsPerCell || !std::has_single_bit(unsigned(samplesPerCell)))
		throw std::invalid_argument("occlusion: samples per cell must be a power of two up to 32");
	OcclusionGrid g;
	g.cells_ = cells;
	g.spc_ = samplesPerCell;
	g.outside_ = noLandHeight ? *noLandHeight : terrain.defaultHeight().value_or(kNoDefaultHeight);  // outside the rectangle
	const int cw = cells[2] - cells[0] + 1, ch = cells[3] - cells[1] + 1;
	if (cw <= 0 || ch <= 0)
		return g;
	g.width_ = cw * g.spc_, g.height_ = ch * g.spc_;
	g.blocker_.assign(size_t(g.width_) * g.height_, g.outside_);
	// The terrain LOD's highest point per sample (-FLT_MAX: no tile), a finer level over a coarser one.
	const bool tiles = std::ranges::any_of(terrainLod, [](const auto& level) { return !level.empty(); });
	std::vector<float> lod, levelHeight;
	if (tiles) {
		lod.assign(g.blocker_.size(), -FLT_MAX);
		for (const auto& level : terrainLod) {
			levelHeight.assign(g.blocker_.size(), -FLT_MAX);
			for (const auto& s : level)
				forEachSurfacePoint(s, world::Terrain::kCellSize / g.spc_ / 2, [&](float x, float y, float z) {
					if (const auto i = g.sampleAt(x, y))
						levelHeight[*i] = std::max(levelHeight[*i], z);
				});
			for (size_t i = 0; i < lod.size(); ++i)
				if (levelHeight[i] > -FLT_MAX)
					lod[i] = levelHeight[i];
		}
	}
	const int step = vertsPerCell / g.spc_;  // vertices per sample side
	for (int cy = 0; cy < ch; ++cy)
		for (int cx = 0; cx < cw; ++cx) {
			const auto index = [&](int i, int j) { return size_t(cy * g.spc_ + j) * g.width_ + size_t(cx) * g.spc_ + i; };
			if (!terrain.hasLand(cells[0] + cx, cells[1] + cy)) {
				const float cs = world::Terrain::kCellSize;
				const auto water = terrain.water((cells[0] + cx + 0.5f) * cs, (cells[1] + cy + 0.5f) * cs);
				for (int j = 0; j < g.spc_; ++j)
					for (int i = 0; i < g.spc_; ++i) {
						float& h = g.blocker_[index(i, j)];
						if (!tiles) {
							// No terrain LOD: the water surface (DynDOLOD's fit: the sea outside the map is flat
							// at water level, not at the default land height), unless a height was given.
							if (const auto w = noLandHeight ? noLandHeight : water)
								h = *w;
						}
						else if (const float t = lod[index(i, j)]; t > -FLT_MAX) {
							h = terrainLodWater && water ? std::max(t, *water) : t;
							++g.terrainLodSamples_;
						}
						// else: no tile, no land drawn there (outside_)
					}
				continue;
			}
			for (int j = 0; j < g.spc_; ++j)
				for (int i = 0; i < g.spc_; ++i) {
					const int gx = (cells[0] + cx) * vertsPerCell + i * step, gy = (cells[1] + cy) * vertsPerCell + j * step;  // world lattice
					float h = -FLT_MAX;
					for (int v = 0; v <= step; ++v)
						for (int u = 0; u <= step; ++u)
							if (auto z = terrain.vertexHeight(gx + u, gy + v))
								h = std::max(h, *z);
					if (h > -FLT_MAX)
						g.blocker_[index(i, j)] = h;
				}
		}
	g.top_ = g.blocker_;
	return g;
}

std::optional<size_t> OcclusionGrid::sampleAt(float x, float y) const
{
	const float size = world::Terrain::kCellSize / spc_;
	const int sx = int(std::floor((x - cells_[0] * world::Terrain::kCellSize) / size)), sy = int(std::floor((y - cells_[1] * world::Terrain::kCellSize) / size));
	if (sx < 0 || sy < 0 || sx >= width_ || sy >= height_)
		return std::nullopt;
	return size_t(sy) * width_ + sx;
}

size_t OcclusionGrid::addObjects(std::span<const OcclusionSurface> meshes, bool blocking)
{
	const auto ground = blocker_;
	for (const auto& m : meshes)
		forEachSurfacePoint(m, world::Terrain::kCellSize / spc_ / 2, [&](float x, float y, float z) {
			if (const auto i = sampleAt(x, y); i && top_[*i] < z) {
				top_[*i] = z;
				if (blocking)
					blocker_[*i] = std::max(blocker_[*i], z);
			}
		});
	size_t raised = 0;
	for (size_t i = 0; i < top_.size(); ++i)
		raised += top_[i] > ground[i];
	return raised;
}


namespace {

	TvdtLayout layoutOf(const LodSettings& tree)
	{
		const auto l = TvdtLayout::of(tree);
		if (!l)
			throw std::invalid_argument(std::format("occlusion: LOD tree stride {} has no TVDT layout", tree.stride));
		return *l;
	}

	const OcclusionSettings& checked(const OcclusionSettings& s)
	{
		if (s.radiusCells < 0 || s.targetPoints < 0 || !std::isfinite(s.clearance) || !std::isfinite(s.eyeHeight) || (s.noLandHeight && !std::isfinite(*s.noLandHeight)))
			throw std::invalid_argument("occlusion: radius and targets must be at least 0, clearance, eye and no-LAND heights finite");
		return s;
	}

}

OcclusionSolver::OcclusionSolver(const world::Terrain& terrain, const LodSettings& tree, const OcclusionSettings& settings, const OcclusionHeights& heights)
	: tree_(tree), layout_(layoutOf(tree)), settings_(checked(settings)),
	  grid_(OcclusionGrid::fromTerrain(terrain, {tree.swX, tree.swY, tree.swX + tree.stride - 1, tree.swY + tree.stride - 1}, settings.samplesPerCell, settings.noLandHeight,
		heights.terrainLod, settings.terrainLodWater))
{
	objectSamples_ = grid_.addObjects(heights.objects, settings_.objectsBlock);
	const int side = layout_.side(0);
	targets_.resize(size_t(side) * side);
	for (int by = 0; by < side; ++by)
		for (int bx = 0; bx < side; ++bx) {
			auto& t = targets_[size_t(by) * side + bx];
			for (int c = 0; c < 16; ++c)
				std::ranges::copy(samples(tree_.swX + bx * 4 + (c & 3), tree_.swY + by * 4 + (c >> 2)), std::back_inserter(t));
			std::ranges::sort(t, [](const Point& p, const Point& q) { return p.h > q.h; });
			if (settings_.targetPoints > 0 && t.size() > size_t(settings_.targetPoints))
				t.resize(settings_.targetPoints);
		}
}

float OcclusionSolver::blockHeight(int bx, int by) const
{
	const int spc = grid_.samplesPerCell();
	return grid_.top((bx * 4 + 2) * spc, (by * 4 + 2) * spc);
}

std::vector<OcclusionSolver::Point> OcclusionSolver::samples(int cellX, int cellY) const
{
	const int spc = grid_.samplesPerCell();
	const int sx = (cellX - tree_.swX) * spc, sy = (cellY - tree_.swY) * spc;
	std::vector<Point> out;
	out.reserve(size_t(spc) * spc);
	for (int j = 0; j < spc; ++j)
		for (int i = 0; i < spc; ++i)
			out.push_back({float(sx + i), float(sy + j), grid_.top(sx + i, sy + j)});
	return out;
}

float OcclusionSolver::clearanceNeeded(const std::vector<Point>& eyes, const std::vector<Point>& targets, float cap, float enough) const
{
	float best = cap;
	for (const Point& t : targets)
		for (const Point& e : eyes) {
			const float dx = t.x - e.x, dy = t.y - e.y;
			const float len = std::max(std::abs(dx), std::abs(dy));
			const float sx = len ? dx / len : 0, sy = len ? dy / len : 0, sh = len ? (t.h - e.h) / len : 0;
			// The highest blocker above this line; given up once it is no better than the best pair.
			float worst = -FLT_MAX;
			// Both ends are inside the grid, so every point between is too (non-negative: + 0.5 rounds).
			for (int s = 1; s < int(len) && worst < best; ++s)
				worst = std::max(worst, grid_.blocker(int(e.x + sx * s + 0.5f), int(e.y + sy * s + 0.5f)) - (e.h + sh * s));
			if (worst == -FLT_MAX)
				return worst;  // nothing between: always seen
			best = std::min(best, worst);
			if (best <= enough)
				return best;
		}
	return best;
}

bool OcclusionSolver::sees(const std::vector<Point>& eyes, const std::vector<Point>& targets) const
{
	// A line is given up once it passes a blocker more than the clearance above it (cap just over the
	// clearance); the first pair within it is enough.
	return clearanceNeeded(eyes, targets, std::nextafter(settings_.clearance, FLT_MAX), settings_.clearance) <= settings_.clearance;
}

std::vector<OcclusionSolver::Point> OcclusionSolver::eyesOf(int cellX, int cellY) const
{
	auto eyes = samples(cellX, cellY);
	for (Point& e : eyes)
		e.h += settings_.eyeHeight;
	std::ranges::sort(eyes, [](const Point& p, const Point& q) { return p.h > q.h; });  // the high ones see most: tried first
	return eyes;
}

std::vector<float> OcclusionSolver::clearances(int cellX, int cellY, float cap) const
{
	const auto eyes = eyesOf(cellX, cellY);
	const int side = layout_.side(0);
	const auto [ownX, ownY] = blockOf(cellX, cellY);
	std::vector<float> out(size_t(side) * side, NAN);
	for (int by = 0; by < side; ++by)
		for (int bx = 0; bx < side; ++bx)
			if (bx == ownX && by == ownY)
				out[size_t(by) * side + bx] = -FLT_MAX;  // always shown
			else if (blockDistance(cellX, cellY, bx, by) <= float(settings_.radiusCells))
				out[size_t(by) * side + bx] = clearanceNeeded(eyes, targets_[size_t(by) * side + bx], cap, -FLT_MAX);
	return out;
}

float OcclusionSolver::blockDistance(int cellX, int cellY, int bx, int by) const
{
	return std::hypot(tree_.swX + bx * 4 + 2.0f - (cellX + 0.5f), tree_.swY + by * 4 + 2.0f - (cellY + 0.5f));
}

std::vector<uint8_t> OcclusionSolver::tvdt(int cellX, int cellY) const
{
	const auto eyes = eyesOf(cellX, cellY);
	const auto [ownX, ownY] = blockOf(cellX, cellY);
	std::vector<uint8_t> out(layout_.byteCount(), 0);
	for (int by = 0, side = layout_.side(0); by < side; ++by)
		for (int bx = 0; bx < side; ++bx) {
			const bool visible = (bx == ownX && by == ownY) || (blockDistance(cellX, cellY, bx, by) <= float(settings_.radiusCells) && sees(eyes, targets_[size_t(by) * side + bx]));
			if (visible)  // the block and every node above it
				for (int level = 0; level <= layout_.topLevel(); ++level)
					setTvdtBit(out, layout_.nodeBit(level, bx >> level, by >> level));
		}
	return out;
}

}
