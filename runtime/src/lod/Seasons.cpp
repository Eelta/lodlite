#include "lod/Seasons.h"

#include "util/GamePath.h"

#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <fstream>
#include <string>

#include <Windows.h>

namespace lodlite::lod
{
	namespace
	{
		using GetCurrentSeasonFn = std::uint32_t (*)();

		std::atomic<bool> s_active{ false };
		std::atomic<GetCurrentSeasonFn> s_getSeasonFn{ nullptr };
		std::atomic<const RE::BGSMaterialObject*> s_singlePassSnow{ nullptr };
		std::atomic<const RE::BGSMaterialObject*> s_multiPassSnow{ nullptr };

		// Fallback INI config used only if po3_SeasonsOfSkyrim.dll is present without GetCurrentSeason export.
		struct FallbackConfig
		{
			std::uint32_t seasonType = 5;
			std::array<std::uint8_t, 12> monthSeasons{ 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 1 };
		};
		FallbackConfig s_fallback;

		std::string trim(std::string_view s)
		{
			while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
				s.remove_prefix(1);
			while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
				s.remove_suffix(1);
			return std::string(s);
		}

		std::string lowerAscii(std::string_view s)
		{
			std::string r(s);
			for (char& c : r)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return r;
		}

		void loadFallbackIni()
		{
			static constexpr std::array<std::string_view, 12> kMonths{
				"morning star", "sun's dawn", "first seed", "rain's hand",
				"second seed", "mid year", "sun's height", "last seed",
				"hearthfire", "frost fall", "sun's dusk", "evening star"
			};
			std::ifstream in(lodlite::util::GamePath("Data\\SKSE\\Plugins\\po3_SeasonsOfSkyrim.ini"));
			if (!in)
				return;
			std::string section, line;
			while (std::getline(in, line)) {
				if (const auto semi = line.find(';'); semi != std::string::npos)
					line.resize(semi);
				if (const auto hash = line.find('#'); hash != std::string::npos)
					line.resize(hash);
				const std::string t = trim(line);
				if (t.empty())
					continue;
				if (t.front() == '[' && t.back() == ']') {
					section = lowerAscii(trim(std::string_view(t).substr(1, t.size() - 2)));
					continue;
				}
				if (section != "settings")
					continue;
				const auto eq = t.find('=');
				if (eq == std::string::npos)
					continue;
				const std::string k = lowerAscii(trim(std::string_view(t).substr(0, eq)));
				const std::string v = trim(std::string_view(t).substr(eq + 1));
				try {
					const auto n = static_cast<std::uint32_t>(std::stoul(v));
					if (k == "season type") {
						s_fallback.seasonType = n;
					} else {
						for (std::size_t i = 0; i < kMonths.size(); ++i)
							if (k == kMonths[i])
								s_fallback.monthSeasons[i] = n <= 4 ? static_cast<std::uint8_t>(n) : 0;
					}
				} catch (...) {
				}
			}
		}

		Season clampSeason(std::uint32_t a_raw) noexcept
		{
			return (a_raw >= 1 && a_raw <= 4) ? static_cast<Season>(a_raw) : Season::kDefault;
		}
	}

	void InitSeasons(bool a_enabled)
	{
		if (!a_enabled) {
			logger::info("seasons: disabled via lodlite.ini");
			return;
		}

		HMODULE mod = GetModuleHandleW(L"po3_SeasonsOfSkyrim.dll");
		if (!mod)
			mod = GetModuleHandleW(L"po3_SeasonsOfSkyrim");
		if (!mod) {
			logger::info("seasons: po3_SeasonsOfSkyrim.dll not loaded (default single-season mode)");
			return;
		}

		const auto fn = reinterpret_cast<GetCurrentSeasonFn>(GetProcAddress(mod, "GetCurrentSeason"));
		s_getSeasonFn.store(fn, std::memory_order_release);
		if (!fn)
			loadFallbackIni();

		const auto* sp = RE::TESForm::LookupByEditorID<RE::BGSMaterialObject>("SOS_WIN_SnowMaterialObjectSP");
		if (!sp)
			sp = RE::TESForm::LookupByEditorID<RE::BGSMaterialObject>("SnowMaterialObject1P");
		const auto* mp = RE::TESForm::LookupByEditorID<RE::BGSMaterialObject>("SOS_WIN_SnowMaterialObjectMP");
		s_singlePassSnow.store(sp, std::memory_order_release);
		s_multiPassSnow.store(mp, std::memory_order_release);
		s_active.store(true, std::memory_order_release);

		logger::info("seasons: detected po3_SeasonsOfSkyrim.dll (mode={}, winter snow shader {})",
			fn ? "GetCurrentSeason export" : "INI+Calendar fallback",
			sp ? "available" : "unavailable");
	}

	bool SeasonsActive() noexcept
	{
		return s_active.load(std::memory_order_acquire);
	}

	Season CurrentSeason() noexcept
	{
		if (!s_active.load(std::memory_order_acquire))
			return Season::kDefault;
		if (const auto fn = s_getSeasonFn.load(std::memory_order_acquire)) {
			return clampSeason(fn());
		}
		if (s_fallback.seasonType == 0)
			return Season::kDefault;
		if (s_fallback.seasonType >= 1 && s_fallback.seasonType <= 4)
			return clampSeason(s_fallback.seasonType);
		if (s_fallback.seasonType == 5) {
			const auto* cal = RE::Calendar::GetSingleton();
			const std::uint32_t month = cal ? cal->GetMonth() : 7u;
			return month < s_fallback.monthSeasons.size()
				? clampSeason(s_fallback.monthSeasons[month])
				: Season::kDefault;
		}
		return Season::kDefault;
	}

	std::string_view SeasonSuffix(Season a_season) noexcept
	{
		switch (a_season) {
		case Season::kWinter: return "WIN";
		case Season::kSpring: return "SPR";
		case Season::kSummer: return "SUM";
		case Season::kAutumn: return "AUT";
		default: return "";
		}
	}

	std::string_view SeasonName(Season a_season) noexcept
	{
		switch (a_season) {
		case Season::kWinter: return "Winter";
		case Season::kSpring: return "Spring";
		case Season::kSummer: return "Summer";
		case Season::kAutumn: return "Autumn";
		default: return "Default";
		}
	}

	std::string SeasonFileSuffix(Season a_season)
	{
		const auto suf = SeasonSuffix(a_season);
		return suf.empty() ? std::string{} : std::format(".{}", suf);
	}

	const RE::BGSMaterialObject* MultiPassWinterSnowShader() noexcept
	{
		return s_multiPassSnow.load(std::memory_order_acquire);
	}

	DirectionalMaterial ApplyWinterSnow(RE::NiAVObject& a_copy, const RE::TESBoundObject* a_base)
	{
		const auto* material = s_singlePassSnow.load(std::memory_order_acquire);
		if (!material)
			return DirectionalMaterial::kNone;

		const auto& d = material->directionalData;
		float angle = 90.0f;
		if (const auto* stat = a_base ? a_base->As<RE::TESObjectSTAT>() : nullptr) {
			const float a = stat->data.materialThresholdAngle;
			if (std::isfinite(a) && a > 0.0f && a <= 180.0f)
				angle = a;
		}
		const float noise = d.noiseUVScale > 0.0f ? d.noiseUVScale : 1.0f;
		const float cosAngle = (angle == 90.0f) ? 0.0f : std::cos(angle * 0.017453292f);
		const RE::NiColorA params{ d.falloffScale, d.falloffBias, 1.0f / noise, cosAngle };

		if (!a_copy.SetProjectedUVData(params, d.singlePassColor, true))
			return DirectionalMaterial::kNoShape;

		RE::BSVisit::TraverseScenegraphGeometries(&a_copy, [](RE::BSGeometry* a_geometry) {
			auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
			if (shader && shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kProjectedUV))
				shader->projectedUVColor.alpha = 1.0f;
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return DirectionalMaterial::kApplied;
	}
}
