#include "engine/Frame.h"

#include "engine/CallHook.h"

#include <mutex>
#include <vector>

namespace lodlite::engine {

namespace {

	std::vector<std::function<void()>> s_callbacks;  // main thread only (added at load)
	std::mutex s_tasksMutex;
	std::vector<std::function<void()>> s_tasks;

	// Main::Update (ID 36564) +0xC26: a call (to ID 21873) after the frame was rendered.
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
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

}

bool InstallFrameHook()
{
	return HookCall<FramePoint>(REL::ID(36564), 0xC26, REL::ID(21873), "frame hook");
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
