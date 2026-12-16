#include "Cli.h"

#include "Gpu.h"
#include "ImageIo.h"
#include "ImageOps.h"
#include "Impostors.h"
#include "Nif.h"
#include "vfs/Mo2Assets.h"

#include <chrono>
#include <cmath>
#include <numbers>
#include <print>

namespace lodlite::cli {

namespace {
	// Coverage at alpha 128, as the runtime alpha test.
	struct Match {
		double iou = 0, colorError = 0;  // colour: mean |difference| / 255 over pixels both cover
	};
	Match compare(const render::Image& truth, const render::Image& test)
	{
		size_t both = 0, either = 0;
		double err = 0;
		for (size_t i = 0; i < truth.rgba.size(); i += 4) {
			const bool a = truth.rgba[i + 3] >= 128, b = test.rgba[i + 3] >= 128;
			either += a || b;
			if (a && b) {
				++both;
				for (int c = 0; c < 3; ++c)
					err += std::abs(int(truth.rgba[i + c]) - int(test.rgba[i + c]));
			}
		}
		return {either ? double(both) / either : 1, both ? err / (both * 3 * 255.0) : 0};
	}

	// Covered pixels over grey, so the PNG shows the cut-out.
	render::Image onGrey(const render::Image& img)
	{
		render::Image o = img;
		for (size_t i = 0; i < o.rgba.size(); i += 4) {
			const bool on = o.rgba[i + 3] >= 128;
			for (int c = 0; c < 3; ++c)
				o.rgba[i + c] = on ? o.rgba[i + c] : 96;
			o.rgba[i + 3] = 255;
		}
		return o;
	}
}

// Bakes one model into an octahedral impostor sheet and checks the runtime blend (CPU reference)
// against true renders from directions between the frames.
int impostor(const Args& a)
{
	auto mo2 = openInputs(a);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	std::string path = vfs::normalizePath(a.target);
	if (!path.starts_with("meshes\\"))
		path = "meshes\\" + path;
	auto bytes = assets.read(path);
	auto meshes = bytes ? nif::readMeshes(*bytes) : std::nullopt;
	if (!meshes) {
		std::println("{}: not found or cannot parse", path);
		return 1;
	}
	auto gpu = render::Gpu::create();
	render::ViewBaker baker(*gpu, [&](const std::string& p) { return assets.read(p); });
	lod::ImpostorBakeConfig cfg;
	if (a.views > 1)
		cfg.frames = a.views;
	if (a.size)
		cfg.image.maxSize = static_cast<uint32_t>(a.size);

	const auto t0 = std::chrono::steady_clock::now();
	const auto sheet = lod::bakeImpostor(baker, *meshes, cfg);
	if (!sheet) {
		std::println("{}: draws nothing", path);
		return 1;
	}
	std::println("{} from {}: {}x{} frames of {} px ({} px sheet) in {:.2f} s; centre ({:.0f}, {:.0f}, {:.0f}), bound radius {:.0f}, frame half side {:.0f}",
		path, assets.origin(path), sheet->frames, sheet->frames, sheet->frameSize, sheet->albedo.width, secondsSince(t0), sheet->centre[0],
		sheet->centre[1], sheet->centre[2], sheet->boundRadius, sheet->radius);
	for (auto& t : baker.missingTextures())
		std::println("  missing texture {}", t);

	const std::string stem = fs::path(path).stem().string();
	fs::create_directories(a.out);
	render::savePng(sheet->albedo, a.out / (stem + "_impostor.png"));
	render::savePng(sheet->normal, a.out / (stem + "_impostor_n.png"));
	render::Image depth(sheet->normal.width, sheet->normal.height);
	for (size_t i = 0; i < depth.rgba.size(); i += 4) {
		std::fill_n(&depth.rgba[i], 3, sheet->normal.rgba[i + 3]);
		depth.rgba[i + 3] = 255;
	}
	render::savePng(depth, a.out / (stem + "_impostor_depth.png"));

	// Directions off the frames (worst case: between three of them), low to high.
	render::BakeSettings truthSettings = cfg.image;
	truthSettings.sphere = std::array<float, 4>{sheet->centre[0], sheet->centre[1], sheet->centre[2], sheet->boundRadius};
	std::vector<render::Image> tiles;
	double iouSum = 0, errSum = 0, iouMin = 1, flatIou = 0;
	int count = 0;
	for (float elevation : {2.0f, 12.0f, 27.0f, 48.0f, 75.0f})
		for (float azimuth : {7.0f, 33.0f, 101.0f, 214.0f}) {
			const float e = elevation * std::numbers::pi_v<float> / 180, z = azimuth * std::numbers::pi_v<float> / 180;
			const render::Vec3 v{std::cos(e) * std::cos(z), std::cos(e) * std::sin(z), std::sin(e)};
			const auto truth = baker.bake(*meshes, {lod::impostorView(v)}, truthSettings);
			if (truth.empty())
				continue;
			const auto flat = compare(truth[0].color, lod::renderImpostor(*sheet, v, truth[0].color.width, 0));
			const auto test = lod::renderImpostor(*sheet, v, truth[0].color.width);
			const auto m = compare(truth[0].color, test);
			std::println("  elevation {:>2.0f} azimuth {:>3.0f}: coverage IoU {:.3f} (flat frames {:.3f}), colour error {:.3f} ({:.3f})", elevation, azimuth, m.iou,
				flat.iou, m.colorError, flat.colorError);
			iouSum += m.iou, errSum += m.colorError, iouMin = std::min(iouMin, m.iou), ++count;
			flatIou += flat.iou;
			if (azimuth == 33.0f) {
				tiles.push_back(onGrey(truth[0].color));
				tiles.push_back(onGrey(test));
			}
		}
	if (count)
		std::println("blend vs truth over {} directions: mean IoU {:.3f} (min {:.3f}; flat frames {:.3f}), mean colour error {:.3f}", count, iouSum / count, iouMin,
			flatIou / count, errSum / count);
	std::vector<const render::Image*> strip;
	for (auto& t : tiles)
		strip.push_back(&t);
	if (!strip.empty())
		render::savePng(render::hstack(strip), a.out / (stem + "_impostor_check.png"));
	std::println("wrote {}", (a.out / (stem + "_impostor*")).string());
	return 0;
}

}
