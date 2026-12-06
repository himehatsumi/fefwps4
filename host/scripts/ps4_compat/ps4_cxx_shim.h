// Force-included (-include) when compiling lifted code against OpenOrbis' older libc++: supplies what nxrecomp/cxx.h uses and the
// library lacks. Not part of upstream; no game data.
#pragma once
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <bit>
#if !defined(__cpp_lib_bit_cast)
namespace std {
template <class To, class From>
constexpr enable_if_t<sizeof(To) == sizeof(From) && is_trivially_copyable_v<To> && is_trivially_copyable_v<From>, To>
bit_cast(const From& from) noexcept { return __builtin_bit_cast(To, from); }
}
#endif
