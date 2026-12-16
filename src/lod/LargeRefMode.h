#pragma once
// What -LargeRef shapes hold (MidRing); its own header so the CLI's Args can name it alone.
#include <cstdint>

namespace lodlite::lod {

enum class LargeRefMode : uint8_t {
	Engine,  // the engine's large refs (WRLD RNAM as the engine filters it), no ring list
	Ring,    // the mid ring (default)
};

}
