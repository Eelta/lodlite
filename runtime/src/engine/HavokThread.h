#pragma once
// Havok's per-thread memory for a thread we create. Havok allocates through a memory router kept
// in a TLS slot (hkMemoryRouter::GetInstance), which only the engine's own threads set up; a NIF
// with havok data (bhkCompressedMeshShapeData) loaded on a thread without one crashes (0.3.0).
// The setup is the engine's own, as in its "hkgpJobsQueue" thread (0x140F9CC80 in 1.6.1170):
// router constructor, hkMemorySystem::ThreadInit, hkBaseSystem::initThread; the reverse on exit.

#include <cstddef>

namespace lodlite::engine {

class HavokThreadScope
{
public:
	// On the thread to set up, before it touches Havok. Does nothing on a thread that has a router.
	explicit HavokThreadScope(const char* a_name);
	~HavokThreadScope();
	HavokThreadScope(const HavokThreadScope&) = delete;
	HavokThreadScope& operator=(const HavokThreadScope&) = delete;

	// The thread has a router (set up here or before).
	[[nodiscard]] bool ok() const { return ok_; }

private:
	alignas(16) std::byte router_[0x100];  // hkMemoryRouter is 0x78; the engine gives it 0x88 on the stack
	bool initialized_ = false;  // ThreadInit ran here (undone on exit)
	bool ok_ = false;
};

}
