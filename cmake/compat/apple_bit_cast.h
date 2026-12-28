// GeneralsX @build bulle21 28/12/2026 Provide std::bit_cast for Xcode 14.2, the last Xcode for macOS 12.
// Its compiler has __builtin_bit_cast, but its C++20 library does not declare std::bit_cast.
#pragma once

#if defined(__cplusplus) && __cplusplus >= 202002L
#include <version>
#include <bit>
#if !defined(__cpp_lib_bit_cast)
#include <type_traits>

namespace std
{
template <class To, class From>
[[nodiscard]] constexpr To bit_cast(const From &from) noexcept
{
	static_assert(sizeof(To) == sizeof(From), "bit_cast requires types of the same size");
	static_assert(is_trivially_copyable<To>::value && is_trivially_copyable<From>::value, "bit_cast requires trivially copyable types");
	return __builtin_bit_cast(To, from);
}
}

#define __cpp_lib_bit_cast 201806L
#endif
#endif
