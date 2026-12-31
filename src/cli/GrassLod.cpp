#include "Cli.h"
#include "GrassLod.h"
#include "vfs/Mo2Assets.h"

#include <print>

namespace lodlite::cli {

int grassLodCmd(const Args& a)
{
	auto mo2 = openToWrite(a);
	const auto files = mo2.plugins();
	const vfs::Mo2Assets assets(mo2, pluginNames(files));

	if (!a.grassLod) {
		const size_t removed = lod::removeGrassLod(a.out);
		std::println("grass LOD disabled: {} output file{} removed", removed, removed == 1 ? "" : "s");
		return 0;
	}

	const auto s = lod::buildGrassLod(files, assets, a.out, a.force, true);
	if (!s.detected)
		std::println("grass LOD: Grass Optimizations not detected in VFS (forced via grasslod command)");
	if (s.upToDate) {
		std::println("grass LOD (Grass Optimizations): current ({} models, {} _LOD0, {} _LOD1, {} shipped; {:.2f} s)",
			s.totalModels, s.keptLod0, s.keptLod1, s.shippedLod0 + s.shippedLod1, s.seconds);
		return 0;
	}
	if (s.sourceTris > 0) {
		std::println("grass LOD (Grass Optimizations): {} models ({} _LOD0 built, {} _LOD1 built, {} kept, {} shipped, {} small, {} collisions, {} missing, {} invalid, {} removed; tris {} -> {} _LOD0 / {} _LOD1; {:.2f} s)",
			s.totalModels, s.builtLod0, s.builtLod1, s.keptLod0 + s.keptLod1, s.shippedLod0 + s.shippedLod1,
			s.skippedSmall, s.skippedCollision, s.skippedMissing, s.skippedInvalid, s.removed,
			s.sourceTris, s.lod0Tris, s.lod1Tris, s.seconds);
	} else {
		std::println("grass LOD (Grass Optimizations): {} models ({} kept, {} shipped, {} small, {} collisions, {} missing, {} invalid, {} removed; {:.2f} s)",
			s.totalModels, s.keptLod0 + s.keptLod1, s.shippedLod0 + s.shippedLod1,
			s.skippedSmall, s.skippedCollision, s.skippedMissing, s.skippedInvalid, s.removed, s.seconds);
	}
	return 0;
}

}
