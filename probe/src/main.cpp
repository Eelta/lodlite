// LOD Probe
//
// In-game diagnostics for lodlite. A localhost socket (tools\probe.py) answers questions about the loaded
// world: references and their 3D, scene graph nodes, LOD shapes and their segment states; it can also run a
// console command, place the free camera and save a screenshot. Read-only apart from those last three.

#include "Commands.h"
#include "Screenshot.h"
#include "Server.h"

namespace
{
	Probe::Settings g_settings;

	void LoadSettings()
	{
		CSimpleIniA ini;
		ini.SetUnicode();
		if (ini.LoadFile("Data/SKSE/Plugins/LodProbe.ini") < 0) {
			logger::warn("LodProbe.ini not found, using defaults");
		}
		g_settings.port = static_cast<std::uint16_t>(ini.GetLongValue("General", "iPort", 27783));
		g_settings.outputDir = ini.GetValue("General", "sOutputDir", "Data/SKSE/Plugins/LodProbe");
		logger::info("port {} output '{}'", g_settings.port, g_settings.outputDir.string());
	}

	// Per-frame main-thread tick: wraps the main loop's call to Main::Update.
	struct MainUpdate
	{
		static void thunk(RE::Main* a_this, float a_arg)
		{
			Probe::Drain();
			func(a_this, a_arg);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
			MainUpdate::func = SKSE::GetTrampoline().write_call<5>(REL::RelocationID(35551, 36544).address() + REL::Relocate(0x11F, 0x160), MainUpdate::thunk);
			Probe::StartServer(g_settings.port, [](const std::string& a_line) { return Probe::RunCommand(a_line, g_settings); });
			logger::info("main update hook installed");
		}
	}
}

SKSEPluginInfo(
	.Version = REL::Version{ 1, 0, 0, 0 },
	.Name = "LodProbe"sv,
	.Author = "Mentally0Unstable"sv,
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary)

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SKSE::AllocTrampoline(14);
	logger::info("LodProbe {} loaded", LODPROBE_VERSION);
	LoadSettings();
	Probe::BindRenderThread();
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
