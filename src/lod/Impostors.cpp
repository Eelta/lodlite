#include "Impostors.h"

#include <algorithm>
#include <cmath>

namespace lodlite::lod {

namespace {
	float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
	Vec3 add(const Vec3& a, const Vec3& b, float k = 1) { return {a[0] + b[0] * k, a[1] + b[1] * k, a[2] + b[2] * k}; }
	Vec3 scale(const Vec3& a, float k) { return {a[0] * k, a[1] * k, a[2] * k}; }
	Vec3 normalize(const Vec3& a, const Vec3& fallback)
	{
		const float l = std::sqrt(dot(a, a));
		return l > 1e-6f ? scale(a, 1 / l) : fallback;
	}

	// Below the horizon the hemisphere has no frames: seen from the horizon instead.
	Vec3 upperHemisphere(Vec3 v)
	{
		v[2] = std::max(v[2], 0.0f);
		return normalize(v, {0, 0, 1});
	}

	// Bilinear RGBA of one frame at frame pixel coordinates (centres at +0.5), clamped to the frame.
	std::array<float, 4> sampleFrame(const render::Image& sheet, uint32_t x0, uint32_t y0, uint32_t size, float u, float v)
	{
		u = std::clamp(u - 0.5f, 0.0f, size - 1.0f);
		v = std::clamp(v - 0.5f, 0.0f, size - 1.0f);
		const uint32_t ix = std::min(static_cast<uint32_t>(u), size - 2), iy = std::min(static_cast<uint32_t>(v), size - 2);
		const float fx = u - ix, fy = v - iy;
		std::array<float, 4> out{};
		for (int c = 0; c < 4; ++c) {
			auto at = [&](uint32_t dx, uint32_t dy) { return static_cast<float>(sheet.at(x0 + ix + dx, y0 + iy + dy)[c]); };
			out[c] = ((at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy) / 255.0f;
		}
		return out;
	}
}

std::array<float, 2> hemiOctEncode(const Vec3& d)
{
	const float s = std::abs(d[0]) + std::abs(d[1]) + std::max(d[2], 0.0f);
	const float x = d[0] / s, y = d[1] / s;
	return {(x + y) * 0.5f + 0.5f, (x - y) * 0.5f + 0.5f};
}

Vec3 hemiOctDecode(float u, float v)
{
	const float ox = u * 2 - 1, oy = v * 2 - 1;
	const float x = (ox + oy) * 0.5f, y = (ox - oy) * 0.5f;
	return normalize({x, y, 1 - std::abs(x) - std::abs(y)}, {0, 0, 1});
}

render::View impostorView(const Vec3& toCamera)
{
	Vec3 up = add({0, 0, 1}, toCamera, -toCamera[2]);
	if (dot(up, up) < 1e-6f)
		up = add({0, 1, 0}, toCamera, -toCamera[1]);
	return {scale(toCamera, -1), normalize(up, {0, 1, 0})};
}

std::vector<render::View> impostorViews(int frames)
{
	std::vector<render::View> v;
	const float last = static_cast<float>(std::max(frames - 1, 1));
	for (int y = 0; y < frames; ++y)
		for (int x = 0; x < frames; ++x)
			v.push_back(impostorView(hemiOctDecode(x / last, y / last)));
	return v;
}

std::optional<ImpostorSheet> bakeImpostor(render::ViewBaker& baker, const std::vector<nif::Mesh>& meshes, const ImpostorBakeConfig& cfg)
{
	Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
	for (auto& m : meshes)
		for (auto& p : m.positions)
			for (int c = 0; c < 3; ++c)
				lo[c] = std::min(lo[c], p[c]), hi[c] = std::max(hi[c], p[c]);
	if (lo[0] > hi[0])
		return std::nullopt;
	const Vec3 centre = scale(add(lo, hi), 0.5f);
	float r2 = 0;
	for (auto& m : meshes)
		for (auto& p : m.positions) {
			const Vec3 d = add({p[0], p[1], p[2]}, centre, -1);
			r2 = std::max(r2, dot(d, d));
		}
	const float bound = std::max(std::sqrt(r2), 1.0f);

	render::BakeSettings bs = cfg.image;
	bs.sphere = std::array<float, 4>{centre[0], centre[1], centre[2], bound};
	const auto views = impostorViews(cfg.frames);
	auto baked = baker.bake(meshes, views, bs);
	if (baked.size() != views.size())
		return std::nullopt;

	ImpostorSheet s;
	s.frames = cfg.frames;
	s.frameSize = baked[0].color.width;
	s.centre = centre;
	s.boundRadius = bound;
	s.top = hi[2];
	s.radius = (baked[0].rect.right - baked[0].rect.left) / 2;
	const uint32_t side = s.frameSize * cfg.frames;
	s.albedo = render::Image(side, side);
	s.normal = render::Image(side, side);
	for (size_t i = 0; i < baked.size(); ++i) {
		const auto& b = baked[i];
		if (b.color.width != s.frameSize || b.color.height != s.frameSize)
			return std::nullopt;  // the sphere framing gives every view one square size
		const Vec3 r = b.view.right(), u = b.view.up, back = scale(b.view.dir, -1);
		const float plane = dot(centre, b.view.dir);
		const uint32_t x0 = static_cast<uint32_t>(i % cfg.frames) * s.frameSize, y0 = static_cast<uint32_t>(i / cfg.frames) * s.frameSize;
		for (uint32_t y = 0; y < s.frameSize; ++y)
			for (uint32_t x = 0; x < s.frameSize; ++x) {
				std::copy_n(b.color.at(x, y), 4, s.albedo.at(x0 + x, y0 + y));
				const uint8_t* n = b.normal.at(x, y);
				const float vx = n[0] / 127.5f - 1, vy = n[1] / 127.5f - 1, vz = n[2] / 127.5f - 1;
				const Vec3 m = normalize(add(add(scale(r, vx), u, vy), back, vz), back);
				uint8_t* o = s.normal.at(x0 + x, y0 + y);
				for (int c = 0; c < 3; ++c)
					o[c] = static_cast<uint8_t>(std::clamp(m[c] * 0.5f + 0.5f, 0.0f, 1.0f) * 255 + 0.5f);
				const float t = b.color.at(x, y)[3] ? (plane - b.depth.data[size_t(y) * s.frameSize + x]) / s.radius : 0.0f;
				o[3] = static_cast<uint8_t>(std::clamp(t * 0.5f + 0.5f, 0.0f, 1.0f) * 255 + 0.5f);
			}
	}
	return s;
}

render::Image renderImpostor(const ImpostorSheet& sheet, const Vec3& toCameraIn, uint32_t size, int parallaxSteps)
{
	const Vec3 v = upperHemisphere(toCameraIn);
	const int n = sheet.frames;
	const float last = static_cast<float>(n - 1);

	// The grid cell under the view direction, split along its diagonal: three frames, barycentric weights.
	const auto g = hemiOctEncode(v);
	const float gx = std::clamp(g[0] * last, 0.0f, last), gy = std::clamp(g[1] * last, 0.0f, last);
	const int bx = std::min(static_cast<int>(gx), n - 2), by = std::min(static_cast<int>(gy), n - 2);
	const float fx = gx - bx, fy = gy - by;
	struct Pick { int x, y; float w; };
	const std::array<Pick, 3> picks = fx + fy < 1 ? std::array<Pick, 3>{{{bx, by, 1 - fx - fy}, {bx + 1, by, fx}, {bx, by + 1, fy}}}
												: std::array<Pick, 3>{{{bx + 1, by + 1, fx + fy - 1}, {bx + 1, by, 1 - fy}, {bx, by + 1, 1 - fx}}};
	struct Frame { Vec3 toCam, right, up; uint32_t x0, y0; float w; };
	std::array<Frame, 3> frames;
	for (int k = 0; k < 3; ++k) {
		const Vec3 fv = hemiOctDecode(picks[k].x / last, picks[k].y / last);
		const auto view = impostorView(fv);
		frames[k] = {fv, view.right(), view.up, picks[k].x * sheet.frameSize, picks[k].y * sheet.frameSize, picks[k].w};
	}

	const auto quad = impostorView(v);
	const Vec3 qr = quad.right(), qu = quad.up;
	render::Image out(size, size);
	const float fs = static_cast<float>(sheet.frameSize);
	for (uint32_t py = 0; py < size; ++py)
		for (uint32_t px = 0; px < size; ++px) {
			const float s = (px + 0.5f) / size * 2 - 1, t = 1 - (py + 0.5f) / size * 2;
			const Vec3 o = scale(add(scale(qr, s), qu, t), sheet.radius);  // quad point - centre
			std::array<float, 4> acc{};
			for (auto& f : frames) {
				if (f.w <= 0)
					continue;
				// Along the view ray onto the plane at depth d (toward this frame's camera, from the
				// centre): first the centre plane, then the depth found there.
				const float facing = std::max(dot(v, f.toCam), 1e-3f);
				float d = 0, u = 0, w = 0;
				bool inside = true;
				for (int step = 0; step <= parallaxSteps && inside; ++step) {
					const Vec3 x = add(o, v, -(dot(o, f.toCam) - d) / facing);
					u = dot(x, f.right) / sheet.radius, w = dot(x, f.up) / sheet.radius;
					inside = std::abs(u) <= 1 && std::abs(w) <= 1;
					if (inside && step < parallaxSteps)
						d = (sampleFrame(sheet.normal, f.x0, f.y0, sheet.frameSize, (u * 0.5f + 0.5f) * fs, (0.5f - w * 0.5f) * fs)[3] * 2 - 1) * sheet.radius;
				}
				if (!inside)
					continue;
				// Colour weighted by coverage too: empty texels' colour does not bleed into edges.
				const auto c = sampleFrame(sheet.albedo, f.x0, f.y0, sheet.frameSize, (u * 0.5f + 0.5f) * fs, (0.5f - w * 0.5f) * fs);
				for (int i = 0; i < 3; ++i)
					acc[i] += c[i] * c[3] * f.w;
				acc[3] += c[3] * f.w;
			}
			uint8_t* p = out.at(px, py);
			for (int i = 0; i < 3; ++i)
				p[i] = static_cast<uint8_t>(std::clamp(acc[3] > 1e-4f ? acc[i] / acc[3] : 0.0f, 0.0f, 1.0f) * 255 + 0.5f);
			p[3] = static_cast<uint8_t>(std::clamp(acc[3], 0.0f, 1.0f) * 255 + 0.5f);
		}
	return out;
}

}
