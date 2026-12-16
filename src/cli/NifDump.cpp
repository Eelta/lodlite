#include "Cli.h"

#include "Nif.h"
#include "vfs/Mo2Assets.h"
#include "vfs/Mo2Instance.h"

#include <print>

namespace lodlite::cli {

int nifdump(const Args& a)
{
	const fs::path direct = u8path(a.target);
	std::error_code ec;
	if (fs::is_regular_file(direct, ec)) {
		std::print("{}", nif::dump(readFile(direct), a.size ? a.size : 200));
		return 0;
	}
	auto mo2 = vfs::Mo2Instance::open(a.instance, a.profile, {}, a.mo2);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	auto bytes = assets.read(a.target);
	if (!bytes) {
		std::println("{} not found ({} archives searched)", a.target, assets.archiveCount());
		return 1;
	}
	std::println("{} from {}", a.target, assets.origin(a.target));
	std::print("{}", nif::dump(*bytes, a.size ? a.size : 200));
	return 0;
}

}
