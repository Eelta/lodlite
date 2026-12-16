#pragma once
// Replaces a 5-byte call in game code with T::thunk; T::func keeps the call's original target.

namespace lodlite::engine {

// a_target: the function the call reaches in 1.6.1170 (read in IDA). Another plugin may have hooked
// the same call first: it then reaches that plugin's code, which T::func calls in turn (logged).
template <class T>
bool HookCall(REL::ID a_id, std::ptrdiff_t a_offset, REL::ID a_target, std::string_view a_what)
{
	const REL::Relocation<std::uintptr_t> site{ a_id, a_offset };
	if (*reinterpret_cast<const std::uint8_t*>(site.address()) != 0xE8) {
		logger::error("{}: unexpected code at ID {}+0x{:X}, not installed", a_what, a_id.id(), a_offset);
		return false;
	}
	T::func = SKSE::GetTrampoline().write_call<5>(site.address(), T::thunk);
	if (T::func.address() != a_target.address())
		logger::warn("{}: the call at ID {}+0x{:X} reached 0x{:X}, not ID {} (another plugin hooks it too): chained", a_what, a_id.id(), a_offset,
			T::func.address(), a_target.id());
	return true;
}

}
