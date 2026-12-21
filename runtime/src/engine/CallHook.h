#pragma once
// Replaces a 5-byte call in game code with T::thunk; T::func keeps the call's original target.

#include <cstdint>
#include <cstring>
#include <string_view>

namespace lodlite::engine {

// Skyrim SE 1.5.97 ABI gate (same idea as FreeClimb's load-time checks): a hook is only
// installed after the executable itself proves the site is the one this port was derived from.
//   * the Address Library RVAs of caller, site and callee must equal the recorded 1.5.97 RVAs;
//   * the callee's first bytes must equal the recorded prologue;
//   * the site must hold a 5-byte E8 call whose rel32 resolves to the recorded callee.
// Any mismatch logs why and returns false without writing anything: fail-closed. A site another
// plugin already redirected counts as a mismatch; this port does not chain unknown targets.
struct HookSpec
{
	std::uint64_t    callerRva;    // RVA of the function containing the call
	std::uint64_t    targetRva;    // RVA of the call's destination (the original callee)
	std::uint64_t    siteRva;      // RVA of the 5-byte call instruction itself
	std::string_view targetBytes;  // leading bytes of the destination function
};

// Checks one function's Address Library RVA and leading bytes without hooking it.
inline bool VerifyFunction(REL::ID a_id, std::uint64_t a_rva, std::string_view a_bytes, std::string_view a_what)
{
	if (a_id.offset() != a_rva) {
		logger::error("{}: SE 1.5.97 ABI check failed (Address Library RVA is 0x{:X}, expected 0x{:X})", a_what, a_id.offset(), a_rva);
		return false;
	}
	if (std::memcmp(reinterpret_cast<const void*>(a_id.address()), a_bytes.data(), a_bytes.size()) != 0) {
		logger::error("{}: SE 1.5.97 ABI check failed (function bytes at RVA 0x{:X} differ)", a_what, a_rva);
		return false;
	}
	return true;
}

template <class T>
bool HookCall(REL::ID a_id, std::ptrdiff_t a_offset, REL::ID a_target, std::string_view a_what, const HookSpec& a_spec)
{
	auto fail = [&](const char* a_why) {
		logger::error("{}: SE 1.5.97 ABI check failed ({}); hook NOT installed", a_what, a_why);
		return false;
	};
	if (a_id.offset() != a_spec.callerRva)
		return fail("caller Address Library RVA mismatch");
	if (a_target.offset() != a_spec.targetRva)
		return fail("callee Address Library RVA mismatch");
	const REL::Relocation<std::uintptr_t> site{ a_id, a_offset };
	if (site.address() - REL::Module::get().base() != a_spec.siteRva)
		return fail("call-site RVA mismatch");
	const auto* p = reinterpret_cast<const std::uint8_t*>(site.address());
	if (p[0] != 0xE8)
		return fail("site is not a 5-byte E8 call (another plugin may have hooked it)");
	std::int32_t rel = 0;
	std::memcpy(&rel, p + 1, sizeof rel);  // unaligned call operand
	if (reinterpret_cast<std::uintptr_t>(p + 5 + rel) != a_target.address())
		return fail("call destination is not the recorded callee (site modified or game build differs)");
	if (std::memcmp(reinterpret_cast<const void*>(a_target.address()), a_spec.targetBytes.data(), a_spec.targetBytes.size()) != 0)
		return fail("callee prologue mismatch");
	T::func = SKSE::GetTrampoline().write_call<5>(site.address(), T::thunk);
	if (T::func.address() != a_target.address()) {
		logger::error("{}: trampoline returned 0x{:X}, expected 0x{:X}", a_what, T::func.address(), a_target.address());
		return false;
	}
	logger::info("{}: SE 1.5.97 hook verified (site RVA 0x{:X} -> callee RVA 0x{:X})", a_what, a_spec.siteRva, a_spec.targetRva);
	return true;
}

}
