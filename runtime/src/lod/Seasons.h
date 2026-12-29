#pragma once
// Runtime Seasons of Skyrim (`po3_SeasonsOfSkyrim.dll`) integration.
//
// Queries Seasons of Skyrim's public `extern "C"` export `GetCurrentSeason()` (with a pure
// INI + RE::Calendar fallback if a future DLL ever omits the export) — zero hooks or fragile
// offsets into po3_SeasonsOfSkyrim.dll, resilient across all Skyrim and SoS updates.
// Also applies single-pass Winter snow (SOS_WIN_SnowMaterialObjectSP) onto MidRing and
// DynamicLod clones so distant full models match the surrounding snowy terrain and object LOD.

#include "lod/DirectionalMaterial.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace lodlite::lod
{
	enum class Season : std::uint8_t
	{
		kDefault = 0,
		kWinter = 1,
		kSpring = 2,
		kSummer = 3,
		kAutumn = 4
	};

	// Call once on the main thread at kDataLoaded (after all SKSE plugins and ESP forms exist).
	void InitSeasons(bool a_enabled);

	// True when Seasons of Skyrim is installed and enabled.
	bool SeasonsActive() noexcept;

	// Current active season (0=Default, 1=Winter, 2=Spring, 3=Summer, 4=Autumn).
	// Fast and safe to call every frame on the main thread or cell callbacks.
	Season CurrentSeason() noexcept;

	// Uppercase 3-letter suffix ("WIN", "SPR", "SUM", "AUT") or "" for kDefault.
	std::string_view SeasonSuffix(Season a_season) noexcept;
	std::string_view SeasonName(Season a_season) noexcept;
	// File insert before extension: "" or ".WIN" / ".SPR" / ".SUM" / ".AUT".
	std::string SeasonFileSuffix(Season a_season);

	// Cached pointer to Seasons of Skyrim's multipass winter snow shader (SOS_WIN_SnowMaterialObjectMP),
	// or nullptr when absent. Thread-safe atomic load for CloneLoader worker threads.
	const RE::BGSMaterialObject* MultiPassWinterSnowShader() noexcept;

	// Projects single-pass Winter snow (SOS_WIN_SnowMaterialObjectSP, fallback SnowMaterialObject1P)
	// onto a cloned NiAVObject on any thread before it is attached.
	DirectionalMaterial ApplyWinterSnow(RE::NiAVObject& a_copy, const RE::TESBoundObject* a_base);
}
