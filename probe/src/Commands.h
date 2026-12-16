#pragma once
// The probe's command set. One text line in, one json line out. Main thread only.
namespace Probe
{
	struct Settings
	{
		std::uint16_t         port = 27783;
		std::filesystem::path outputDir;
	};

	std::string RunCommand(const std::string& a_line, const Settings& a_settings);
}
