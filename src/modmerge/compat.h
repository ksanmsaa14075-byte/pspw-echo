// SPDX-License-Identifier: GPL-3.0-or-later
// What the ported merge uses from C++20 and the toolchain's libc++ 11 lacks: std::ranges algorithms (over a whole
// range, with a projection) and std::bit_cast. The port keeps ReSkate's code and spells them mm::ranges / mm::bit_cast.
#pragma once
#include <algorithm>
#include <functional>
#include <iterator>
#include <type_traits>
#include <utility>
#include <xmmintrin.h>

namespace mm {

// The game's threads flush denormal floats (MXCSR FTZ and DAZ): the EBX reader widens each float to a double and the
// writer narrows it back, which there turns the game's 0x00000001 / 0x80000001 into 0 / -0 (2026-11-22, a
// FloatCurveCollectionAsset written on the console differed from the same code on the host in those two words only).
// Hold one of these for the whole read / merge / write, on the thread that does it; it puts the mode back.
class ExactFloats {
public:
    ExactFloats() noexcept : saved_(_mm_getcsr()) { _mm_setcsr(saved_ & ~0x8040u); }
    ~ExactFloats() { _mm_setcsr(saved_); }
    ExactFloats(const ExactFloats &) = delete;
    ExactFloats &operator=(const ExactFloats &) = delete;
    [[nodiscard]] unsigned saved() const noexcept { return saved_; }

private:
    unsigned saved_;
};

template <class To, class From> constexpr To bit_cast(const From &value) noexcept {
    static_assert(sizeof(To) == sizeof(From));
    return __builtin_bit_cast(To, value);
}

namespace ranges {
struct identity {
    template <class T> constexpr T &&operator()(T &&value) const noexcept { return std::forward<T>(value); }
};

// The comparator and the predicate see projected values, as in std::ranges.
template <class C, class P> auto by(C &c, P &p) {
    return [&](auto &&a, auto &&b) { return std::invoke(c, std::invoke(p, a), std::invoke(p, b)); };
}
template <class F, class P> auto on(F &f, P &p) {
    return [&](auto &&a) { return std::invoke(f, std::invoke(p, a)); };
}

template <class R, class C = std::less<>, class P = identity> void sort(R &&r, C c = {}, P p = {}) {
    std::sort(std::begin(r), std::end(r), by(c, p));
}
template <class R, class C = std::less<>, class P = identity> void stable_sort(R &&r, C c = {}, P p = {}) {
    std::stable_sort(std::begin(r), std::end(r), by(c, p));
}
template <class R, class T, class P = identity> auto find(R &&r, const T &value, P p = {}) {
    return std::find_if(std::begin(r), std::end(r), [&](auto &&a) { return std::invoke(p, a) == value; });
}
template <class R, class F, class P = identity> auto find_if(R &&r, F f, P p = {}) {
    return std::find_if(std::begin(r), std::end(r), on(f, p));
}
template <class R, class F, class P = identity> bool any_of(R &&r, F f, P p = {}) {
    return std::any_of(std::begin(r), std::end(r), on(f, p));
}
template <class R, class F, class P = identity> bool all_of(R &&r, F f, P p = {}) {
    return std::all_of(std::begin(r), std::end(r), on(f, p));
}
template <class R, class F, class P = identity> bool none_of(R &&r, F f, P p = {}) {
    return std::none_of(std::begin(r), std::end(r), on(f, p));
}
template <class R, class F, class P = identity> auto count_if(R &&r, F f, P p = {}) {
    return std::count_if(std::begin(r), std::end(r), on(f, p));
}
template <class R, class T, class U> void replace(R &&r, const T &from, const U &to) {
    std::replace(std::begin(r), std::end(r), from, to);
}
template <class R, class O, class F> auto transform(R &&r, O out, F f) { return std::transform(std::begin(r), std::end(r), out, f); }
template <class A, class B, class C = std::equal_to<>> bool equal(A &&a, B &&b, C c = {}) {
    return std::equal(std::begin(a), std::end(a), std::begin(b), std::end(b), c);
}
template <class R> void reverse(R &&r) { std::reverse(std::begin(r), std::end(r)); }
template <class R, class O> auto reverse_copy(R &&r, O out) { return std::reverse_copy(std::begin(r), std::end(r), out); }
template <class R, class O> auto copy(R &&r, O out) { return std::copy(std::begin(r), std::end(r), out); }
template <class R, class T, class C = std::less<>, class P = identity> auto lower_bound(R &&r, const T &value, C c = {}, P p = {}) {
    return std::lower_bound(std::begin(r), std::end(r), value, [&](auto &&a, const T &v) { return std::invoke(c, std::invoke(p, a), v); });
}
template <class R, class C = std::equal_to<>, class P = identity> auto adjacent_find(R &&r, C c = {}, P p = {}) {
    return std::adjacent_find(std::begin(r), std::end(r), by(c, p));
}
} // namespace ranges
} // namespace mm
