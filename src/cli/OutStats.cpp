#include "Cli.h"

#include "OutputStats.h"

#include <ostream>
#include <print>

namespace lodlite::cli {

// lod::outputStats of an output folder (tools\\regress.py), JSON to --report or stdout.
int outStats(const Args& a)
{
	const auto st = lod::outputStats(u8path(a.target));
	if (a.report.empty()) {
		std::print("{}", st.json);
		return 0;
	}
	writeFile(a.report, st.json);
	std::println("{} worlds, {} problems; report {}", st.worlds, st.problems, a.report.string());
	return 0;
}

}
