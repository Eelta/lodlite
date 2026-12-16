#pragma once

namespace Probe
{
	// Call once from the thread that renders (the one the plugin is loaded on). The D3D context is not thread-safe:
	// using it from any other thread while the game renders deadlocks the driver.
	void BindRenderThread();

	// Saves the back buffer as a png. Does nothing and returns false when called from another thread than the bound one.
	bool SaveBackBuffer(const std::filesystem::path& a_file);
}
