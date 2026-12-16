#pragma once
// Localhost command socket. A background thread reads one command per line and waits for its reply;
// the commands themselves run on the main thread (Drain, called once per frame from the Main::Update hook),
// because the scene graph, the camera and the D3D context are only safe to touch there.
namespace Probe
{
	using Handler = std::function<std::string(const std::string&)>;

	void StartServer(std::uint16_t a_port, Handler a_handler);

	// Runs every command that arrived since the last call. Main thread only.
	void Drain();
}
