#include "Cli.h"

#include "TexGenDerive.h"
#include "TexGenDerivedRules.h"
#include "TexGenRules.h"
#include "TexGenTextures.h"
#include "util/Files.h"
#include "vfs/Mo2Assets.h"
#include "vfs/Mo2Instance.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <print>

namespace lodlite::cli {

namespace {
	// Rules TexGen keeps for its own intermediate images (other rules' sources), not LOD textures.
	bool isIntermediate(std::string_view dest) { return dest.starts_with("dyndolod-temp\\"); }

	// Same place and size as fractions of the texture (within 2%), same file.
	bool sameTile(const lod::TexGenRule& theirs, const lod::TexGenTile& t, const lod::TexGenRule& ours, const lod::TexGenTile& o)
	{
		auto near = [](float a, float b) { return std::abs(a - b) <= 0.02f; };
		return o.source == t.source && near(t.x / theirs.width, o.x / ours.width) && near(t.y / theirs.height, o.y / ours.height) &&
			near(t.w / theirs.width, o.w / ours.width) && near(t.h / theirs.height, o.h / ours.height);
	}

	// Every tile of TexGen's rule has a derived tile like it (derived grids never overlap, so a
	// match is one to one).
	bool sameLayout(const lod::TexGenRule& theirs, const lod::TexGenRule& ours)
	{
		return theirs.tiles.size() == ours.tiles.size() && std::ranges::all_of(theirs.tiles, [&](const lod::TexGenTile& t) {
			return std::ranges::any_of(ours.tiles, [&](const lod::TexGenTile& o) { return sameTile(theirs, t, ours, o); });
		});
	}

	// Largest tint difference between matching tiles: gamma and brightness.
	std::pair<float, int> tintDifference(const lod::TexGenRule& theirs, const lod::TexGenRule& ours)
	{
		std::pair<float, int> d{0.f, 0};
		for (auto& t : theirs.tiles)
			for (auto& o : ours.tiles)
				if (sameTile(theirs, t, ours, o)) {
					for (int c = 0; c < 3; ++c)
						d.first = std::max(d.first, std::abs(t.gamma[c] - o.gamma[c]));
					d.second = std::max(d.second, std::abs(t.brightness - o.brightness));
				}
		return d;
	}

	std::vector<std::string> distinctSources(const lod::TexGenRule& r)
	{
		std::vector<std::string> out;
		for (auto& t : r.tiles)
			if (std::ranges::find(out, t.source) == out.end())
				out.push_back(t.source);
		return out;
	}

	std::string join(const std::vector<std::string>& v)
	{
		std::string s;
		for (auto& x : v)
			s += (s.empty() ? "" : " ") + x;
		return s;
	}

	// --derive: for each LOD texture whose rule needs the program folder and that ships, the rule
	// derived from the shipped copy with TexGen's own sources among the candidates (does the fit
	// find the layout?) and with the file-name candidates alone (what a build without the rules
	// would get); and how well TexGen's own layout fits the shipped copy (a copy made with another
	// rule fits it badly). The shipped copy must not be TexGen's output (--compare it): that one was
	// stitched from the winning copies, not the lowest ones.
	void compareDerived(const lod::TexGenRules& withProgram, const lod::TexGenRules& modsOnly, const vfs::AssetSource& assets, const fs::path& report)
	{
		lod::TexGenDeriver deriver(assets);
		size_t tried = 0, compound = 0, layout = 0, layoutByName = 0, unreadable = 0, noSource = 0, theirsWorse = 0;
		std::string text = "lod texture\tgrid\tunits ours\tunits theirs\terror\terror theirs\tlayout\tlayout by name\terror by name\t"
						   "gamma diff\tbrightness diff\tsources\tderived sources\tname candidates\n";
		for (auto& [dest, rule] : withProgram.all()) {
			const lod::TexGenRule* mine = modsOnly.find(dest);
			if (isIntermediate(dest) || (mine && *mine == rule) || !assets.stamp(dest))
				continue;
			if (std::ranges::any_of(rule.tiles, [](auto& t) { return isIntermediate(t.source); })) {
				++compound;  // stitched from other rules' images
				continue;
			}
			if (!deriver.shippedReadable(dest)) {
				++unreadable;
				continue;
			}
			const auto byName = deriver.nameCandidates(dest);
			const auto sources = distinctSources(rule);
			std::vector<std::string> withTruth = byName;
			for (auto& s : sources)
				if (std::ranges::find(withTruth, s) == withTruth.end())
					withTruth.push_back(s);
			const auto d = deriver.derive(dest, withTruth);
			if (!d) {
				++noSource;  // none of TexGen's sources or name candidates is readable
				continue;
			}
			++tried;
			const auto n = byName.empty() ? std::nullopt : deriver.derive(dest, byName);
			const auto theirError = deriver.fitError(dest, rule);
			const bool same = sameLayout(rule, d->rule), sameByName = n && sameLayout(rule, n->rule);
			layout += same;
			layoutByName += sameByName;
			theirsWorse += !same && theirError && *theirError > d->error + 2;
			const auto [dg, db] = same ? tintDifference(rule, d->rule) : std::pair<float, int>{0.f, 0};
			auto layoutText = [](bool s, const auto& r) { return s ? "same" : r ? "differs" : "no candidates"; };
			auto errorText = [](const auto& r) { return r ? std::format("{:.1f}", r->error) : std::string("-"); };
			std::format_to(std::back_inserter(text), "{}\t{}x{}\t{}x{}\t{}x{}\t{:.1f}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", dest, d->columns, d->rows,
				d->rule.width, d->rule.height, rule.width, rule.height, d->error, theirError ? std::format("{:.1f}", *theirError) : "-",
				same ? "same" : "differs", layoutText(sameByName, n), errorText(n),
				same ? std::format("{:.2f}", dg) : "-", same ? std::to_string(db) : "-", join(sources), join(distinctSources(d->rule)), join(byName));
		}
		std::println("derived rules: {} LOD textures derived ({} stitched from other rules' images skipped, {} shipped copies unreadable, {} with no "
					 "readable source); layout as TexGen's: {} with its sources among the candidates, {} from file names alone; {} "
					 "differ where TexGen's own layout fits the shipped copy worse (by > 2/255: made with another rule)",
			tried, compound, unreadable, noSource, layout, layoutByName, theirsWorse);
		if (!report.empty())
			writeFile(report, text);
	}

	// What deriveMissingTexGenRules adds as a --texgen-program 0 build runs it: to the mods' rules
	// alone (checked against the program's rules for the same LOD textures), and of those the ones
	// with no rule even with the program folder (what a default build adds). No cache: rules does not
	// mark --out as output, and its view of the files (--compare left out) is not a build's.
	void reportMissing(const lod::TexGenRules& withProgram, const lod::TexGenRules& modsOnly, const vfs::AssetSource& assets)
	{
		auto noProgram = modsOnly;
		const auto s = lod::deriveMissingTexGenRules(noProgram, assets, {});
		std::println("derived rules for shipped LOD textures with no rule (mods' rules only): {} such textures, {} with name candidates, {} fitted, {} "
					 "from the cache, {} under the error limit ({:.1f} s)",
			s.lodTextures, s.withCandidates, s.fitted, s.cached, s.accepted, s.seconds);
		size_t covered = 0, same = 0, buildable = 0, withoutAny = 0;
		for (auto& [dest, d] : noProgram.all()) {
			if (modsOnly.find(dest))
				continue;
			const lod::TexGenRule* rule = withProgram.find(dest);
			withoutAny += !rule;
			if (rule) {
				++covered;
				same += sameLayout(*rule, d);
				buildable += lod::texGenBuildable(d, noProgram, assets);
			}
		}
		std::println("  {} replace program rules ({} with TexGen's layout, {} buildable); {} are LOD textures no rule covers even with the program folder",
			covered, same, buildable, withoutAny);
	}
}

// Where TexGen's stitched-texture rules come from and what a build without the DynDOLOD program
// folder loses (BACKLOG 3): the rules read from mods' Data\DynDOLOD\ alone against those with the
// program's Configs folder too. A LOD texture whose rule only the program folder has (or whose
// rule it changes) falls back to the copy a mod ships (stale: stitched from the textures of its
// author's setup) or, with none, is missing. --compare <mod dir>: leave that mod out, e.g.
// TexGen's output, whose copies would otherwise stand in. --report: one line per such texture
// (with --derive: per derived rule, see compareDerived).
int rules(const Args& a)
{
	const auto mo2 = openInputs(a, a.compare);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	const auto dirs = texGenRuleDirs(a, mo2);
	if (dirs.empty())
		std::println("program rule folder: none (no TexGen or DynDOLOD registered in MO2)");

	std::vector<std::string> notes;
	const auto withProgram = lod::TexGenRules::load(dirs, assets, names, &notes);
	const auto modsOnly = lod::TexGenRules::load({}, assets, names);
	std::map<std::string, size_t> byOrigin;
	for (auto& f : withProgram.sources())
		++byOrigin[f.origin];
	for (auto& [origin, n] : byOrigin)
		std::println("rule files: {} from {}", n, origin);
	for (auto& n : notes)
		std::println("{}", n);

	const auto count = [&](const lod::TexGenRules& r) {
		std::pair<size_t, size_t> n;  // LOD textures, buildable ones
		for (auto& [dest, rule] : r.all())
			if (!isIntermediate(dest)) {
				++n.first;
				n.second += lod::texGenBuildable(rule, r, assets);
			}
		return n;
	};
	const auto [all, allBuildable] = count(withProgram);
	const auto [mods, modsBuildable] = count(modsOnly);
	std::println("LOD textures with the program folder: {}, {} buildable; mods' rules only: {}, {} buildable", all, allBuildable, mods, modsBuildable);

	size_t lost = 0, shipped = 0;
	std::string text = "lod texture\tmods' rule\tshipped by\n";
	for (auto& [dest, rule] : withProgram.all()) {
		const lod::TexGenRule* mine = modsOnly.find(dest);
		if (isIntermediate(dest) || (mine && *mine == rule))
			continue;
		++lost;
		const bool has = assets.stamp(dest) != 0;
		shipped += has;
		std::format_to(std::back_inserter(text), "{}\t{}\t{}\n", dest, mine ? "differs" : "none", has ? assets.origin(dest) : "(none: missing)");
	}
	std::println("LOD textures whose rule needs the program folder: {}; without it {} fall back to a shipped copy, {} have no texture", lost, shipped,
		lost - shipped);
	if (a.derive && a.compare.empty())
		std::println("derive: no --compare <TexGen output>: its copies stand in for the shipped ones and skew the fit");
	if (a.derive) {
		compareDerived(withProgram, modsOnly, assets, a.report);
		reportMissing(withProgram, modsOnly, assets);
	}
	else if (!a.report.empty())
		writeFile(a.report, text);
	return 0;
}

}
