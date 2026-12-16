#include "engine/HavokThread.h"

namespace lodlite::engine {

namespace {
	using Flags = RE::hkMemorySystem::Flags;
	constexpr auto kAll = RE::hkMemorySystem::FlagBits::kAll;

	RE::hkMemoryRouter* constructRouter(void* a_storage)
	{
		using Fn = RE::hkMemoryRouter*(void*);
		static REL::Relocation<Fn*> fn{ REL::ID(57052) };  // hkMemoryRouter::hkMemoryRouter
		return fn(a_storage);
	}

	RE::hkMemorySystem* memorySystem()
	{
		using Fn = RE::hkMemorySystem*();
		static REL::Relocation<Fn*> fn{ REL::ID(58064) };  // hkMemorySystem::getInstance
		return fn();
	}

	void initThread(RE::hkMemoryRouter* a_router)
	{
		using Fn = std::int64_t(RE::hkMemoryRouter*);
		static REL::Relocation<Fn*> fn{ REL::ID(57711) };  // hkBaseSystem::initThread: router into TLS, per-thread data
		fn(a_router);
	}

	void quitThread()
	{
		using Fn = std::int64_t();
		static REL::Relocation<Fn*> fn{ REL::ID(57712) };  // hkBaseSystem::quitThread
		fn();
	}
}

HavokThreadScope::HavokThreadScope(const char* a_name)
{
	if (RE::hkMemoryRouter::GetInstancePtr()) {
		ok_ = true;
		return;
	}
	auto* system = memorySystem();
	if (!system) {
		logger::error("havok: no memory system yet, {} gets no router", a_name);
		return;
	}
	auto* router = constructRouter(router_);
	system->ThreadInit(*router, a_name, Flags(kAll));
	initialized_ = true;
	initThread(router);
	ok_ = RE::hkMemoryRouter::GetInstancePtr() == router;
	if (!ok_)
		logger::error("havok: router for {} not in the TLS slot after initThread", a_name);
}

HavokThreadScope::~HavokThreadScope()
{
	if (!initialized_)
		return;
	if (ok_)
		quitThread();  // needs the router in the TLS slot
	if (auto* system = memorySystem())
		system->ThreadQuit(*reinterpret_cast<RE::hkMemoryRouter*>(router_), Flags(kAll));
}

}
