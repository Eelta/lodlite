#pragma once

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include <SimpleIni.h>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace logger = SKSE::log;
using namespace std::literals;
using json = nlohmann::ordered_json;
