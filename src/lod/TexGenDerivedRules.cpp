#include "TexGenDerivedRules.h"

#include "LodMaterials.h"
#include "TexGenDerive.h"
#include "util/Files.h"
#include "util/Hash.h"
#include "util/Text.h"
#include "util/Time.h"

#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <fstream>

namespace lodlite::lod {

namespace fs = std::filesystem;

namespace {
	constexpr std::string_view kHeader = "lodlite texgen-derived 1";

	struct Fit {
		uint64_t key = 0;
		float error = -1;  // < 0: nothing fits (shipped copy or every candidate unreadable)
		TexGenRule rule;
	};

	// One line per LOD texture: path|key|error|alpha|tile|tile..., each tile a rule-file line.
	std::string formatFit(const Fit& f)
	{
		std::string s = std::format("{}|{:x}|{}|{}", f.rule.dest, f.key, f.error, f.rule.alpha ? 1 : 0);
		for (auto& t : f.rule.tiles)
			s += "|" + formatTexGenRuleLine(t, f.rule);
		return s;
	}

	std::optional<Fit> parseFit(std::string_view line)
	{
		const auto c = splitTrimmed(line, '|');
		Fit f;
		if (c.size() < 4 || std::from_chars(c[1].data(), c[1].data() + c[1].size(), f.key, 16).ec != std::errc() ||
			std::from_chars(c[2].data(), c[2].data() + c[2].size(), f.error).ec != std::errc())
			return std::nullopt;
		f.rule.dest = c[0];
		f.rule.alpha = c[3] == "1";
		for (size_t i = 4; i < c.size(); ++i) {
			TexGenTile t;
			TexGenRule shape;
			if (!parseTexGenRuleLine(c[i], t, shape) || shape.dest != f.rule.dest)
				return std::nullopt;
			f.rule.width = shape.width;
			f.rule.height = shape.height;
			f.rule.tiles.push_back(std::move(t));
		}
		return f;
	}

	std::map<std::string, Fit, std::less<>> readCache(const fs::path& path)
	{
		std::map<std::string, Fit, std::less<>> fits;
		if (path.empty())
			return fits;
		std::ifstream in(path, std::ios::binary);
		std::string line;
		if (!std::getline(in, line) || line != kHeader)
			return fits;
		while (std::getline(in, line))
			if (auto f = parseFit(line))
				fits[f->rule.dest] = std::move(*f);
		return fits;
	}

	// A shipped LOD texture a rule could stitch: "lod" ends its name (rocks01lod, x_lod: what
	// nameCandidates strips), not lodlite's own output or terrain LOD.
	bool derivable(std::string_view p)
	{
		return p.ends_with(".dds") && isLodTexture(p) && fileStem(p).ends_with("lod") && !p.starts_with(kLodliteTextures) &&
			!p.starts_with("textures\\terrain\\");
	}

	// Synthesize 1:1 strip-alpha rules for *noalpha.dds LOD textures when no explicit TexGen rule
	// exists (e.g. when Tools\DynDOLOD is not installed). Covers both shipped *noalpha.dds copies
	// and the standard vanilla/DynDOLOD-Resources strip-alpha targets whose base texture is present.
	void addNoAlphaRules(TexGenRules& rules, const vfs::AssetSource& assets)
	{
		std::set<std::string, std::less<>> targets{
			"textures\\effects\\fxwhitewater01noalpha.dds",
			"textures\\landscape\\glacierslabnoalpha.dds",
			"textures\\landscape\\snow01noalpha.dds",
			"textures\\architecture\\highhrothgar\\hhwin02noalpha.dds",
			"textures\\architecture\\riften\\riftenwindows02noalpha.dds",
			"textures\\architecture\\solitude\\swindow03noalpha.dds",
		};
		assets.listFiles("textures", [&](const std::string& p) {
			if (p.ends_with("noalpha.dds") && !p.ends_with("_n.dds") && !p.starts_with(kLodliteTextures))
				targets.insert(p);
		});
		std::vector<TexGenRule> added;
		constexpr std::string_view kSuffix = "noalpha.dds";
		for (const std::string& dest : targets) {
			if (rules.find(dest))
				continue;
			if (dest.size() <= kSuffix.size())
				continue;
			const std::string src = dest.substr(0, dest.size() - kSuffix.size()) + ".dds";
			if (!assets.stamp(src))
				continue;
			TexGenRule r;
			r.dest = dest;
			r.width = r.height = 1.0f;
			r.alpha = false;
			TexGenTile t;
			t.source = src;
			t.w = t.h = 1.0f;
			t.x = t.y = 0.0f;
			r.tiles.push_back(std::move(t));
			added.push_back(std::move(r));
		}
		if (!added.empty())
			rules.addMissing(std::move(added));
	}
}

TexGenDeriveStats deriveMissingTexGenRules(TexGenRules& rules, const vfs::AssetSource& assets, const fs::path& out, const TexGenDeriveConfig& cfg)
{
	addNoAlphaRules(rules, assets);
	const fs::path cache = out.empty() ? fs::path() : out / "lodlite" / "texgen.derived";
	const auto t0 = std::chrono::steady_clock::now();
	TexGenDeriveStats stats;
	std::vector<std::string> dests;
	std::set<std::string, std::less<>> shipped;  // with a rule or not: the cache keeps fits while the texture ships
	assets.listFiles("textures", [&](const std::string& p) {
		if (!derivable(p))
			return;
		shipped.insert(p);
		if (!rules.find(p))
			dests.push_back(p);
	});
	stats.lodTextures = dests.size();

	const auto cached = readCache(cache);
	TexGenDeriver deriver(assets);
	std::map<std::string, Fit, std::less<>> fits;  // the cache to write
	std::vector<TexGenRule> accepted;
	for (const std::string& dest : dests) {
		const auto candidates = deriver.nameCandidates(dest);
		if (candidates.empty())
			continue;
		++stats.withCandidates;
		Fnv h;
		h.add(kTexGenDeriveVersion).add(assets.stamp(dest));
		for (auto& c : candidates)
			h.str(c).add(assets.copiesStamp(c));  // derive reads the lowest copy
		Fit f;
		if (auto it = cached.find(dest); it != cached.end() && it->second.key == h.h) {
			f = it->second;
			++stats.cached;
		} else {
			f.key = h.h;
			f.rule.dest = dest;
			if (auto d = deriver.derive(dest, candidates)) {
				f.rule = std::move(d->rule);
				f.error = d->error;
			}
			++stats.fitted;
		}
		if (f.error >= 0 && f.error <= cfg.maxError)
			accepted.push_back(f.rule);
		fits.emplace(dest, std::move(f));
	}
	stats.accepted = accepted.size();
	rules.addMissing(std::move(accepted));

	size_t dropped = 0;
	for (auto& [dest, f] : cached)
		if (!shipped.contains(dest))
			++dropped;
		else
			fits.try_emplace(dest, f);  // a texture that has a rule now keeps its fit for when it has none again
	if (!cache.empty() && (stats.fitted || dropped)) {
		std::string text = std::string(kHeader) + "\n";
		for (auto& [dest, f] : fits)
			text += formatFit(f) + "\n";
		tryReplaceFile(cache, text);  // a cache: a failed write only costs the next run's time
	}
	stats.seconds = secondsSince(t0);
	return stats;
}

}
