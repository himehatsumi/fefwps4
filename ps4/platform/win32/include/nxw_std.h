// Force-included into every runtime C++ TU: C++20 library pieces OpenOrbis' libc++ 11 lacks. Compiled with -fno-char8_t so that
// u8string is plain std::string (libc++ 11's std::filesystem::path::u8string() returns std::string and path has no char8_t ctor).
#pragma once
#include <atomic>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
namespace std {
#if !defined(__cpp_lib_concepts)
// the few <concepts> names the runtime uses (libc++ 11 ships the header without them)
template <class From, class To> concept convertible_to = is_convertible_v<From, To> && requires { static_cast<To>(declval<From>()); };
#endif
#if !defined(__cpp_lib_int_pow2)
template <class T> constexpr int bit_width(T x) noexcept { return x == 0 ? 0 : (sizeof(T) > 4 ? 64 - __builtin_clzll(static_cast<unsigned long long>(x)) : 32 - __builtin_clz(static_cast<unsigned>(x))); }
template <class T> constexpr T bit_floor(T x) noexcept { return x == 0 ? T(0) : static_cast<T>(T(1) << (bit_width(x) - 1)); }
template <class T> constexpr T bit_ceil(T x) noexcept { return x <= 1 ? T(1) : static_cast<T>(T(1) << bit_width(static_cast<T>(x - 1))); }
#endif
using u8string = string;
using u8string_view = string_view;
#if !defined(__cpp_lib_atomic_ref)
// std::atomic_ref (C++20) over the __atomic builtins; integral and pointer T only (all the runtime uses).
template <class T>
class atomic_ref {
    T* p_;
public:
    using value_type = T;
    static constexpr bool is_always_lock_free = __atomic_always_lock_free(sizeof(T), 0);
    explicit atomic_ref(T& r) noexcept : p_(&r) {}
    atomic_ref(const atomic_ref&) noexcept = default;
    atomic_ref& operator=(const atomic_ref&) = delete;
    T load(memory_order o = memory_order_seq_cst) const noexcept { return __atomic_load_n(p_, static_cast<int>(o)); }
    void store(T v, memory_order o = memory_order_seq_cst) const noexcept { __atomic_store_n(p_, v, static_cast<int>(o)); }
    T operator=(T v) const noexcept { store(v); return v; }
    operator T() const noexcept { return load(); }
    T exchange(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_exchange_n(p_, v, static_cast<int>(o)); }
    bool compare_exchange_strong(T& e, T d, memory_order s = memory_order_seq_cst) const noexcept {
        return __atomic_compare_exchange_n(p_, &e, d, false, static_cast<int>(s), static_cast<int>(s) == __ATOMIC_RELEASE ? __ATOMIC_RELAXED : static_cast<int>(s) == __ATOMIC_ACQ_REL ? __ATOMIC_ACQUIRE : static_cast<int>(s));
    }
    bool compare_exchange_weak(T& e, T d, memory_order s = memory_order_seq_cst) const noexcept { return compare_exchange_strong(e, d, s); }
    bool compare_exchange_strong(T& e, T d, memory_order s, memory_order f) const noexcept {
        return __atomic_compare_exchange_n(p_, &e, d, false, static_cast<int>(s), static_cast<int>(f));
    }
    bool compare_exchange_weak(T& e, T d, memory_order s, memory_order f) const noexcept { return compare_exchange_strong(e, d, s, f); }
    T fetch_add(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_fetch_add(p_, v, static_cast<int>(o)); }
    T fetch_sub(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_fetch_sub(p_, v, static_cast<int>(o)); }
    T fetch_or(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_fetch_or(p_, v, static_cast<int>(o)); }
    T fetch_and(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_fetch_and(p_, v, static_cast<int>(o)); }
    T fetch_xor(T v, memory_order o = memory_order_seq_cst) const noexcept { return __atomic_fetch_xor(p_, v, static_cast<int>(o)); }
};
#endif
}  // namespace std
