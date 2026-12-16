#pragma once
#include <chrono>

namespace lodlite {

inline double secondsSince(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }

}
