#include "Cli.h"

#include "Nif.h"
#include "vfs/Mo2Assets.h"
#include "vfs/Mo2Instance.h"

#include <fstream>
#include <ostream>
#include <print>
#include <stdexcept>
#include <unordered_map>

namespace lodlite::cli {

// Features of each full-model shape listed in a LODGen VC file (model, shape, True/False),
// written as TSV: finds the rule that decides whether LOD keeps vertex colours.
int vcprobe(const Args& a)
{
	auto mo2 = openInputs(a);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	std::ifstream in(a.compare);
	if (!in)
		throw std::runtime_error("cannot read " + a.compare.string());
	auto out = createFile(a.report);
	out << "model\tshape\tvc\tfound\tf1\tf2\tncol\tminLum\tmeanLum\tminA\twhiteFrac\tdiffuse\n";
	std::unordered_map<std::string, std::optional<std::vector<nif::Mesh>>> cache;
	std::string line;
	size_t n = 0;
	while (std::getline(in, line) && (a.size == 0 || n < size_t(a.size))) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		const auto t1 = line.find('\t'), t2 = line.rfind('\t');
		if (t1 == std::string::npos || t2 == t1)
			continue;
		const std::string model = line.substr(0, t1), shape = line.substr(t1 + 1, t2 - t1 - 1), vc = line.substr(t2 + 1);
		auto it = cache.find(model);
		if (it == cache.end()) {
			std::optional<std::vector<nif::Mesh>> m;
			if (auto b = assets.read(model))
				m = nif::readMeshes(*b);
			it = cache.emplace(model, std::move(m)).first;
		}
		++n;
		const nif::Mesh* hit = nullptr;
		if (it->second)
			for (auto& m : *it->second)
				if (m.name == shape) {
					hit = &m;
					break;
				}
		if (!hit) {
			out << std::format("{}\t{}\t{}\t0\t\t\t\t\t\t\t\t\n", model, shape, vc);
			continue;
		}
		float minL = 1, sumL = 0, minA = 1;
		size_t white = 0;
		for (auto& c : hit->colors) {
			const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
			minL = std::min(minL, l), sumL += l, minA = std::min(minA, c[3]);
			white += l > 0.98f;
		}
		const size_t nc = hit->colors.size();
		out << std::format("{}\t{}\t{}\t1\t{:08X}\t{:08X}\t{}\t{:.3f}\t{:.3f}\t{:.3f}\t{:.3f}\t{}\n", model, shape, vc, hit->material.flags1,
			hit->material.flags2, nc, nc ? minL : -1.0f, nc ? sumL / nc : -1.0f, nc ? minA : -1.0f, nc ? double(white) / nc : -1.0,
			hit->material.textures[0]);
	}
	finishFile(out, a.report);
	std::println("{} rows -> {}", n, a.report.string());
	return 0;
}

}
