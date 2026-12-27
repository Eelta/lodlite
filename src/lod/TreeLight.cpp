#include "TreeLight.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

namespace lodlite::lod {

namespace {
	constexpr float kSun = 1.0f, kAmbient = 0.35f;  // about a clear day's share of sky light
	constexpr float kPi = std::numbers::pi_v<float>;
	constexpr float kGamma = 1.6f;          // the shaders' step from lit colour to radiance
	constexpr double kOvercastWeight = 2;   // against 1 for each sun
	constexpr double kMinGain = 0.4, kMaxGain = 3;
	constexpr uint32_t kPixelStep = 2;      // every other pixel each way is plenty for a mean

	// What object LOD makes of some cards: as TreeLight::Surface::light.
	std::vector<Rgb> cardLight(const TreeImpostor& tree, const std::vector<size_t>& cards)
	{
		const auto& lights = treeLights();
		std::vector<Rgb> sum(lights.size());
		double total = 0;
		for (size_t ci : cards) {
			const render::BakedView& card = tree.cards[ci].image;
			const auto& [dir, up] = card.view;
			const auto right = card.view.right();
			struct Side {
				double weight;
				float facing;  // -1: seen from behind, where the normals are mirrored
				std::vector<std::array<float, 3>> suns;  // in the card's space
			};
			std::vector<Side> sides;
			for (auto& v : treeLightViews()) {
				const float f = v.dir[0] * dir[0] + v.dir[1] * dir[1] + v.dir[2] * dir[2];
				Side s{std::abs(f), f < 0 ? -1.0f : 1.0f, {}};
				for (auto& l : lights) {
					const auto sun = l.towardSun(v);
					auto along = [&](const render::Vec3& a) { return sun[0] * a[0] + sun[1] * a[1] + sun[2] * a[2]; };
					s.suns.push_back({along(right), along(up), -along(dir) * s.facing});
				}
				sides.push_back(std::move(s));
			}
			const float unit = (card.rect.top - card.rect.bottom) / card.color.height;
			for (uint32_t y = 0; y < card.color.height; y += kPixelStep) {
				const float vertex = kCardBrightness * cardShade((card.rect.top - (y + 0.5f) * unit) * up[2] + tree.cards[ci].offset * dir[2], tree);
				for (uint32_t x = 0; x < card.color.width; x += kPixelStep) {
					const uint8_t* c = card.color.at(x, y);
					if (c[3] < 128)
						continue;
					const uint8_t* m = card.normal.at(x, y);
					const float n[3] = {m[0] / 127.5f - 1, m[1] / 127.5f - 1, m[2] / 127.5f - 1};
					Rgb base;
					for (int k = 0; k < 3; ++k)
						base[k] = c[k] / 255.0 * vertex;
					for (auto& s : sides) {
						for (size_t l = 0; l < lights.size(); ++l) {
							const float facing = std::max(0.0f, n[0] * s.suns[l][0] + n[1] * s.suns[l][1] + n[2] * s.suns[l][2]);
							const double lit = (facing * lights[l].sun + lights[l].ambient) * s.weight;
							for (int k = 0; k < 3; ++k)
								sum[l][k] += base[k] * lit;
						}
						total += s.weight;
					}
				}
			}
		}
		if (total > 0)
			for (auto& l : sum)
				for (double& c : l)
					c /= total;
		return sum;
	}
}

const std::vector<render::GameLight>& treeLights()
{
	static const std::vector<render::GameLight> lights = [] {
		std::vector<render::GameLight> l{{0, 0, 0, kAmbient}};
		for (float elevation : {20.0f, 50.0f})
			for (int k = 0; k < 4; ++k)
				l.push_back({k * kPi / 2, elevation * kPi / 180, kSun, kAmbient});
		return l;
	}();
	return lights;
}

const std::vector<render::View>& treeLightViews()
{
	static const std::vector<render::View> views = [] {
		std::vector<render::View> v;
		for (int k = 0; k < 4; ++k) {
			const float a = (k + 0.3f) * kPi / 2;
			v.push_back({{std::sin(a), std::cos(a), 0}, {0, 0, 1}});
		}
		return v;
	}();
	return views;
}

CrownShape crownShape(const TreeLight& model)
{
	const auto& s = model.leaf.pixels > 0 ? model.leaf : model.all;
	const double overcast = luminance(s.light[0]);
	double front = 0, back = 0;
	for (size_t l = 1; l < s.light.size(); ++l)
		if (const float b = treeLights()[l].bearing; b == 0 || b == kPi)
			(b == 0 ? front : back) += std::max(0.0, luminance(s.light[l]) - overcast);
	const double through = front > 0 ? std::clamp(back / front, 0.0, 1.0) : 0.0;

	// The light a full tree passes on reaches every leaf, which one normal per pixel cannot do for a
	// level sun. Leaning up comes closest, as such a normal takes light from all sides; turning
	// further than kMaxWrap would only trade an even crown for a dark edge in front light.
	constexpr float kSolidLift = 0.4f, kThroughLift = 2.0f;
	constexpr float kMinWrap = 1.05f, kMaxWrap = 1.6f;
	CrownShape shape{kMinWrap, static_cast<float>(std::lerp(kSolidLift, kThroughLift, through))};
	auto backToFront = [&](float wrap) {
		constexpr int kSteps = 32;
		const float unit = 1 / std::hypot(1.0f, shape.lift);
		double f = 0, b = 0;
		for (auto& l : treeLights())
			if (l.bearing == 0 && l.sun > 0)
				for (int i = 0; i < kSteps; ++i) {
					const float level = std::cos(l.elevation) * std::cos((i + 0.5f) / kSteps * wrap), up = std::sin(l.elevation) * shape.lift;
					f += std::max(0.0f, up + level) * unit, b += std::max(0.0f, up - level) * unit;
				}
		return b / f;
	};
	while (shape.wrap < kMaxWrap && backToFront(shape.wrap) < through)
		shape.wrap += 0.05f;
	return shape;
}

void matchLight(TreeImpostor& tree, size_t first, size_t last, const std::vector<bool>& wood, const TreeLight& model)
{
	std::vector<size_t> leafCards, woodCards;
	for (size_t i = first; i < last; ++i)
		(wood[i - first] ? woodCards : leafCards).push_back(i);
	// A trunk drawn in a leaf shape (or the reverse) has nothing of its own to be measured against.
	if (model.wood.pixels <= 0)
		leafCards.insert(leafCards.end(), woodCards.begin(), woodCards.end()), woodCards.clear();
	else if (model.leaf.pixels <= 0)
		woodCards.insert(woodCards.end(), leafCards.begin(), leafCards.end()), leafCards.clear();

	for (auto [cards, target] : {std::pair{&leafCards, &model.leaf}, {&woodCards, &model.wood}}) {
		if (cards->empty() || target->pixels <= 0)
			continue;
		const auto now = cardLight(tree, *cards);
		// The factor on the cards' colours that brings some lights right on average.
		auto fit = [&](auto&& value, auto&& counts) {
			double sum = 0, weights = 0;
			for (size_t l = 0; l < now.size(); ++l)
				if (counts(l)) {
					const double w = l == 0 ? kOvercastWeight : 1;
					sum += w * std::log(std::max(value(target->light[l]), 1e-6) / std::max(value(now[l]), 1e-6));
					weights += w;
				}
			return std::exp(sum / weights);
		};
		// Brightness from all lights; tint without the sun beside or behind the tree, whose white
		// highlights would wash the leaves out in every other light.
		auto facing = [](size_t l) { return l == 0 || treeLights()[l].bearing == 0; };
		const double bright = fit(luminance, [](size_t) { return true; }) / fit(luminance, facing);
		Rgb gain;
		for (int c = 0; c < 3; ++c)
			gain[c] = std::clamp(bright * fit([c](const Rgb& v) { return v[c]; }, facing), kMinGain, kMaxGain);
		for (size_t i : *cards) {
			auto& rgba = tree.cards[i].image.color.rgba;
			for (size_t p = 0; p < rgba.size(); ++p)
				if (p % 4 != 3)
					rgba[p] = static_cast<uint8_t>(std::min(rgba[p] * gain[p % 4] + 0.5, 255.0));
		}
	}
}

float pbrVertexOcclusion(const vfs::AssetSource& assets)
{
	constexpr float kDefault = 1;
	const auto bytes = assets.read("skse\\plugins\\communityshaders\\settingsuser.json");
	if (!bytes)
		return kDefault;
	const auto j = nlohmann::json::parse(bytes->begin(), bytes->end(), nullptr, false);
	if (!j.is_object() || !j.contains("True PBR") || !j["True PBR"].is_object())
		return kDefault;
	const auto& v = j["True PBR"].value("VertexAOStrength", nlohmann::json());
	return v.is_number() ? std::clamp(v.get<float>(), 0.0f, 1.0f) : kDefault;
}

double luminance(const Rgb& c) { return 0.2125 * c[0] + 0.7154 * c[1] + 0.0721 * c[2]; }

TreeLight measureLight(render::ViewBaker& baker, const std::vector<nif::Mesh>& meshes, const render::ShadeSettings& settings)
{
	const size_t lights = treeLights().size();
	TreeLight out;
	for (auto* s : {&out.leaf, &out.wood, &out.all})
		s->light.assign(lights, {});
	auto add = [](TreeLight::Surface& s, size_t light, const std::array<float, 3>& rgb) {
		for (int c = 0; c < 3; ++c)
			s.light[light][c] += std::pow(std::max(rgb[c], 0.0f), 1 / kGamma);
		s.pixels += light == 0;
	};
	for (auto& view : baker.shade(meshes, treeLightViews(), treeLights(), settings))
		for (size_t l = 0; l < lights; ++l)
			for (size_t i = 0; i < view[l].rgb.size(); ++i)
				if (const auto surface = view[l].surface[i]; surface != render::LitImage::None) {
					add(surface == render::LitImage::Leaf ? out.leaf : out.wood, l, view[l].rgb[i]);
					add(out.all, l, view[l].rgb[i]);
				}
	for (auto* s : {&out.leaf, &out.wood, &out.all})
		if (s->pixels > 0)
			for (auto& l : s->light)
				for (double& c : l)
					c /= s->pixels;
	return out;
}

}
