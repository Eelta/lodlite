#include "Cli.h"

#include "vfs/Mo2Assets.h"
#include "vfs/Mo2Instance.h"

#include <print>

namespace lodlite::cli {

// Every file below a Data folder, with the mod or archive it comes from.
int listFolder(const Args& a)
{
	auto mo2 = vfs::Mo2Instance::open(a.instance, a.profile, {}, a.mo2);
	const auto names = pluginNames(mo2.plugins());
	vfs::Mo2Assets assets(mo2, names);
	size_t n = 0;
	assets.listFiles(a.target, [&](const std::string& p) {
		if (n++ < static_cast<size_t>(a.size ? a.size : 200))
			std::println("{}  <- {}", p, assets.origin(p));
	});
	std::println("{} files below {}", n, a.target);
	return 0;
}

}
