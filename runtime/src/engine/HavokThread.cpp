#include "engine/HavokThread.h"

#include "engine/CallHook.h"

namespace lodlite::engine {

namespace {
	// Verified against Skyrim SE 1.5.97:
	//   SE 77459 (RVA 0xDF8BF0) is bhkThreadMemoryRouter's constructor: it stores flags at +0x238,
	//     copies the name to +0x240, stack size at +0x248, thread id at +0x24C, an 'initialized'
	//     byte at +0x250, constructs hkMemoryRouter at +0x1C0 (0x1C0 + 0x78 == 0x238) and, when
	//     deferInit is false, calls SE 77461 to register the router with hkMemorySystem::ThreadInit.
	//     The engine's own callers allocate 0x258 bytes and pass r8d=0x5000, flags=3.
	//   SE 77460 (RVA 0xDF8CA0) is the destructor (unregisters, destroys name and router).
	//   SE 57558 (RVA 0x9E3BB0) is hkMemorySystem::getInstance (`mov rax,[rip+..]; ret`).
	// AE ids in the upstream code were 79336 / 79337 / 58064.
	constexpr std::size_t kRouterOffset = 0x1C0;
	constexpr std::uint32_t kDefaultStackSize = 0x5000;
	constexpr std::uint32_t kInitAllFlags = 3;  // hkMemorySystem::FlagBits::kAll
	constexpr std::uint64_t kTlsSlotRva = 0x2F50B74;  // SE 520865, hkMemoryRouter::GetInstancePtr's TLS slot

	bool idsVerified()
	{
		static const bool ok = [] {
			const bool result =
				VerifyFunction(REL::ID(57558), 0x9E3BB0, "\x48\x8B\x05\xE9\xE2\x56\x02\xC3"sv, "hkMemorySystem::getInstance") &&
				VerifyFunction(REL::ID(77459), 0xDF8BF0, "\x48\x89\x4C\x24\x08\x41\x56\x48\x83\xEC\x30\x48"sv, "bhkThreadMemoryRouter::ctor") &&
				VerifyFunction(REL::ID(77460), 0xDF8CA0, "\x40\x53\x48\x83\xEC\x30\x48\xC7\x44\x24\x20\xFE"sv, "bhkThreadMemoryRouter::dtor");
			if (REL::ID(520865).offset() != kTlsSlotRva) {
				logger::error("havok: SE 1.5.97 ABI check failed (TLS slot RVA is 0x{:X}, expected 0x{:X})", REL::ID(520865).offset(), kTlsSlotRva);
				return false;
			}
			if (result)
				logger::info("havok: SE 1.5.97 ABI verified (router ctor 77459/0xDF8BF0, dtor 77460/0xDF8CA0, getInstance 57558/0x9E3BB0)");
			return result;
		}();
		return ok;
	}

	RE::hkMemorySystem* memorySystem()
	{
		using Fn = RE::hkMemorySystem*();
		static REL::Relocation<Fn*> fn{ REL::ID(57558) };
		return fn();
	}

	void* constructThreadMemoryRouter(void* a_storage, const RE::BSFixedString* a_name, std::uint32_t a_stackSize, bool a_deferInit, std::uint32_t a_flags)
	{
		using Fn = void*(void*, const RE::BSFixedString*, std::uint32_t, bool, std::uint32_t);
		static REL::Relocation<Fn*> fn{ REL::ID(77459) };
		return fn(a_storage, a_name, a_stackSize, a_deferInit, a_flags);
	}

	void destroyThreadMemoryRouter(void* a_storage)
	{
		using Fn = void(void*);
		static REL::Relocation<Fn*> fn{ REL::ID(77460) };
		fn(a_storage);
	}
}

HavokThreadScope::HavokThreadScope(const char* a_name)
{
	if (RE::hkMemoryRouter::GetInstancePtr()) {
		ok_ = true;
		return;
	}
	if (!idsVerified())
		return;
	if (!memorySystem()) {
		logger::error("havok: no memory system yet, {} gets no router", a_name ? a_name : "");
		return;
	}
	const RE::BSFixedString name(a_name ? a_name : "");
	constructThreadMemoryRouter(storage_, &name, kDefaultStackSize, false, kInitAllFlags);
	initialized_ = true;
	auto* expected = reinterpret_cast<RE::hkMemoryRouter*>(storage_ + kRouterOffset);
	ok_ = RE::hkMemoryRouter::GetInstancePtr() == expected;
	if (!ok_)
		logger::error("havok: router for {} not in the TLS slot after bhkThreadMemoryRouter init", a_name ? a_name : "");
}

HavokThreadScope::~HavokThreadScope()
{
	if (!initialized_)
		return;
	destroyThreadMemoryRouter(storage_);
}

}
