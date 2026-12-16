#include "CrownShade.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace lodlite::render {

namespace {
	bool isLeaf(const nif::Material& m) { return m.hasAlpha && (m.alphaFlags & 0x201); }  // alpha test or blend

	float smoothstep(float e0, float e1, float x)
	{
		const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}
}

std::vector<std::vector<float>> crownShade(const std::vector<nif::Mesh>& meshes, float strength)
{
	std::vector<std::vector<float>> out;
	for (auto& m : meshes)
		out.emplace_back(m.positions.size(), 1.0f);
	if (strength <= 0)
		return out;

	std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
	bool any = false;
	for (auto& m : meshes)
		if (isLeaf(m.material))
			for (auto& p : m.positions) {
				any = true;
				for (int c = 0; c < 3; ++c)
					lo[c] = std::min(lo[c], p[c]), hi[c] = std::max(hi[c], p[c]);
			}
	if (!any)
		return out;
	std::array<float, 3> centre, radius;
	for (int c = 0; c < 3; ++c) {
		centre[c] = (lo[c] + hi[c]) / 2;
		radius[c] = std::max((hi[c] - lo[c]) / 2, 1.0f);
	}
	for (size_t mi = 0; mi < meshes.size(); ++mi)
		for (size_t i = 0; i < meshes[mi].positions.size(); ++i) {
			const auto& p = meshes[mi].positions[i];
			float q[3], len2 = 0;
			for (int c = 0; c < 3; ++c) {
				q[c] = (p[c] - centre[c]) / radius[c];
				len2 += q[c] * q[c];
			}
			// Depth: 0 on the crown's ellipsoid and outside it, 1 at its centre. Low: 0 at
			// mid height and above, 1 at the crown's bottom and below (trunk under the crown).
			const float depth = smoothstep(0.0f, 0.7f, 1.0f - std::sqrt(len2));
			const float low = std::clamp(-q[2], 0.0f, 1.0f);
			out[mi][i] = 1.0f - strength * std::clamp(0.7f * depth + 0.3f * low, 0.0f, 1.0f);
		}
	return out;
}

}
