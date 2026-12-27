#include "engine/Frame.h"

#include "engine/CallHook.h"
#include "lod/CloneLoader.h"
#include "util/Profile.h"

#include <mutex>
#include <vector>

namespace lodlite::engine {

namespace {

	std::vector<std::function<void()>> s_callbacks;  // main thread only (added at load)
	std::mutex s_tasksMutex;
	std::vector<std::function<void()>> s_tasks;

	// Skyrim SE 1.5.97: Main::Update (SE ID 35565, RVA 0x5B2FF0) +0x743 calls SE ID 21400
	// (RVA 0x2E6380): a 0x40-byte TLS-reset helper with no arguments and no return value, the
	// last independent call before the function's epilogue. The AE code hooks +0xC26 inside the
	// same tail; Community Shaders 2.0.8 maps that AE site to SE +0x748 (a call to a `ret 0` stub)
	// and hooks it itself. +0x743 is one instruction earlier and is not shared with CS, so this
	// port uses it and keeps the strict pristine-site check (no chaining on unknown targets).
	struct FramePoint
	{
		static void thunk()
		{
			func();
			std::vector<std::function<void()>> tasks;
			{
				std::lock_guard lock(s_tasksMutex);
				tasks.swap(s_tasks);
			}
			for (auto& t : tasks)
				t();
			for (auto& c : s_callbacks)
				c();
			if (lodlite::prof::Enabled())
				lodlite::prof::EndFrame(lodlite::lod::CloneLoaderQueued());
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

}

bool InstallFrameHook()
{
	// SE bytes: E8 48 2C D3 FF at RVA 0x5B3733; callee prologue resets TLS offsets 0x638/0x610/0x630.
	// Explicit length: the prologue contains NUL bytes, so a "..."sv literal would stop at the first one.
	constexpr std::string_view kCalleeBytes{ "\x8B\x0D\x82\x10\x1B\x03\x65\x48\x8B\x04\x25\x58\x00\x00\x00", 15 };
	constexpr HookSpec kSpec{
		.callerRva = 0x5B2FF0,
		.targetRva = 0x2E6380,
		.siteRva = 0x5B3733,
		.targetBytes = kCalleeBytes,
	};
	return HookCall<FramePoint>(REL::ID(35565), 0x743, REL::ID(21400), "frame hook", kSpec);
}

void AddFrameCallback(std::function<void()> a_callback)
{
	s_callbacks.push_back(std::move(a_callback));
}

void QueueMainThreadTask(std::function<void()> a_task)
{
	std::lock_guard lock(s_tasksMutex);
	s_tasks.push_back(std::move(a_task));
}

}
