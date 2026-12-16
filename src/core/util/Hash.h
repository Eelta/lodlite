#pragma once
// FNV-1a, 64-bit: content keys for caches and change detection (not cryptographic).
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace lodlite {

struct Fnv {
	uint64_t h = 1469598103934665603ull;

	Fnv& bytes(const void* data, size_t n)
	{
		auto* p = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < n; ++i)
			h = (h ^ p[i]) * 1099511628211ull;
		return *this;
	}
	template <class T>
		requires std::is_trivially_copyable_v<T>
	Fnv& add(const T& v)
	{
		return bytes(&v, sizeof v);
	}
	Fnv& str(std::string_view s)
	{
		add(s.size());
		return bytes(s.data(), s.size());
	}
};

}
