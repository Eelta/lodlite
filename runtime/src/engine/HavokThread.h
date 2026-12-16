#pragma once
// Havok's per-thread memory for a thread we create. Havok allocates through a memory router kept
// in a TLS slot (hkMemoryRouter::GetInstance), which only the engine's own threads set up; a NIF
// with havok data (bhkCompressedMeshShapeData) loaded on a thread without one crashes (0.3.0).
// Every native Skyrim thread uses bhkThreadMemoryRouter (REL::ID 79336/79337, size 0x258), which
// wraps bhkThreadMemorySource in a per-thread hkThreadMemory front-end and registers under the
// engine's Havok thread-init spinlock. Without hkThreadMemory, cross-thread frees mismatch
// bhkThreadMemorySource's small-block buckets (224/384/448 vs hkThreadMemory's 256/512) and
// corrupt the pool.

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
	alignas(16) std::byte storage_[0x260]{};  // bhkThreadMemoryRouter (0x258 bytes: hkThreadMemory + hkMemoryRouter)
	bool initialized_ = false;                // bhkThreadMemoryRouter ctor ran here (dtor runs on exit)
	bool ok_ = false;
};

}
