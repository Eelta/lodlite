#pragma once
// Nearest-point queries on a uniform grid: "is there a point within tol of p". The grid cell
// must be at least tol (only the 27 neighbouring cells are searched).
#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace lodlite::lod {

class PointIndex {
public:
	using P = std::array<float, 3>;
	explicit PointIndex(const std::vector<P>& pts, float cell = 32.0f) : cell_(cell)
	{
		for (auto& p : pts)
			grid_[key(p)].push_back(p);
	}

	// Share of pts (every n-th, at most maxSamples) lying within tol (<= cell) of an indexed point.
	double matched(const std::vector<P>& pts, float tol, size_t maxSamples = 20000) const
	{
		if (pts.empty())
			return 0;
		const size_t step = std::max<size_t>(1, pts.size() / maxSamples);
		size_t n = 0, hit = 0;
		for (size_t i = 0; i < pts.size(); i += step, ++n)
			hit += near(pts[i], tol);
		return double(hit) / n;
	}

	bool near(const P& p, float tol) const
	{
		auto [kx, ky, kz] = key(p);
		for (int dx = -1; dx <= 1; ++dx)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dz = -1; dz <= 1; ++dz) {
					auto it = grid_.find({kx + dx, ky + dy, kz + dz});
					if (it == grid_.end())
						continue;
					for (auto& q : it->second) {
						const float ex = p[0] - q[0], ey = p[1] - q[1], ez = p[2] - q[2];
						if (ex * ex + ey * ey + ez * ez <= tol * tol)
							return true;
					}
				}
		return false;
	}

private:
	using Key = std::tuple<int, int, int>;
	struct Hash {
		size_t operator()(const Key& k) const { return std::get<0>(k) * 73856093u ^ std::get<1>(k) * 19349663u ^ std::get<2>(k) * 83492791u; }
	};
	Key key(const P& p) const { return {int(std::floor(p[0] / cell_)), int(std::floor(p[1] / cell_)), int(std::floor(p[2] / cell_))}; }
	float cell_;
	std::unordered_map<Key, std::vector<P>, Hash> grid_;
};

}
