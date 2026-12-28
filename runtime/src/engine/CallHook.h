#pragma once
// Replaces a 5-byte E8 call in game code with T::thunk; T::func keeps the call's original target.
// Checks the known offset hint first (preserving chaining when another SKSE plugin hooked the same
// site before us), then falls back to scanning the caller for the Nth E8 call targeting a_target
// so shifted offsets across Skyrim versions (SE 1.5.97, AE/GOG 1.6.x, AE 1.7.x+) resolve cleanly.

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <vector>

namespace lodlite::engine {

namespace detail {

	inline std::optional<std::uintptr_t> DecodeCallTarget(std::uintptr_t a_site) noexcept
	{
		if (*reinterpret_cast<const std::uint8_t*>(a_site) != 0xE8)
			return std::nullopt;
		std::int32_t rel = 0;
		std::memcpy(&rel, reinterpret_cast<const void*>(a_site + 1), sizeof(rel));
		return static_cast<std::uintptr_t>(static_cast<std::intptr_t>(a_site + 5) + rel);
	}

	inline bool IsExecutableAddress(std::uintptr_t a_addr) noexcept
	{
		MEMORY_BASIC_INFORMATION mbi{};
		if (!::VirtualQuery(reinterpret_cast<const void*>(a_addr), &mbi, sizeof(mbi)))
			return false;
		if (mbi.State != MEM_COMMIT)
			return false;
		const DWORD p = mbi.Protect & 0xFFu;
		return p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
	}

}

template <class T>
bool HookCall(REL::RelocationID a_caller, REL::RelocationID a_target, std::size_t a_scanLimit,
	std::size_t a_occurrence, std::ptrdiff_t a_hintOffset, std::string_view a_what,
	std::size_t a_expectedCalls = 1)
{
	const auto& mod = REL::Module::get();
	const auto text = mod.segment(REL::Segment::textx);
	const std::uintptr_t textBegin = text.address();
	const std::uintptr_t textEnd = textBegin + text.size();
	auto inGameCode = [&](std::uintptr_t a_addr) noexcept {
		return a_addr >= textBegin && a_addr < textEnd;
	};

	const std::uintptr_t callerAddr = a_caller.address();
	const std::uintptr_t targetAddr = a_target.address();

	std::uintptr_t resolved = 0;
	bool chained = false;
	bool dynamicMatch = false;

	const bool hintValid = a_hintOffset > 0 && callerAddr >= textBegin &&
		callerAddr + static_cast<std::uintptr_t>(a_hintOffset) + 5 <= textEnd;
	const std::uintptr_t hintSite = hintValid ? callerAddr + static_cast<std::uintptr_t>(a_hintOffset) : 0;
	bool hintIsExternalExec = false;

	if (hintValid) {
		if (const auto dst = detail::DecodeCallTarget(hintSite)) {
			if (*dst == targetAddr) {
				resolved = hintSite;
			} else if (!inGameCode(*dst) && detail::IsExecutableAddress(*dst)) {
				hintIsExternalExec = true;
			}
		}
	}

	std::vector<std::uintptr_t> exactMatches;
	if (resolved == 0 && callerAddr >= textBegin && callerAddr + 5 <= textEnd) {
		const std::uintptr_t scanEnd = std::min(callerAddr + a_scanLimit, textEnd);
		for (std::uintptr_t p = callerAddr; p + 5 <= scanEnd; ++p) {
			if (const auto dst = detail::DecodeCallTarget(p); dst && *dst == targetAddr)
				exactMatches.push_back(p);
		}
		if (exactMatches.size() > a_occurrence &&
			(!hintIsExternalExec || exactMatches.size() >= a_expectedCalls)) {
			resolved = exactMatches[a_occurrence];
			dynamicMatch = true;
		}
	}

	if (resolved == 0 && hintIsExternalExec) {
		resolved = hintSite;
		chained = true;
	} else if (resolved == 0 && exactMatches.size() > a_occurrence) {
		resolved = exactMatches[a_occurrence];
		dynamicMatch = true;
	}

	if (resolved == 0) {
		logger::error("{}: call to ID {} not found inside ID {} (hint +0x{:X}, Skyrim {}), not installed",
			a_what, a_target.id(), a_caller.id(), a_hintOffset, mod.version().string());
		return false;
	}

	const std::ptrdiff_t off = static_cast<std::ptrdiff_t>(resolved - callerAddr);
	T::func = SKSE::GetTrampoline().write_call<5>(resolved, T::thunk);
	if (chained || T::func.address() != targetAddr)
		logger::warn("{}: the call at ID {}+0x{:X} reached 0x{:X}, not ID {} (another plugin hooks it too): chained",
			a_what, a_caller.id(), off, T::func.address(), a_target.id());
	else if (dynamicMatch && off != a_hintOffset)
		logger::info("{}: resolved dynamically at ID {}+0x{:X} (hint was +0x{:X})", a_what, a_caller.id(), off, a_hintOffset);
	return true;
}

}
