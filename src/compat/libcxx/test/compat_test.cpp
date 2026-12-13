// Host check of src/compat/libcxx against the host's own C++23 library: the shortest float text, the float parse and
// std::format, case by case and on random values. make compat-test
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <random>
#include <string>

static int failures;

static void check_double(double v) {
    char a[64], b[64];
    auto ra = std::__compat_cc::shortest(a, a + sizeof a, v, 17);
    auto rb = std::to_chars(b, b + sizeof b, v);
    const std::string ours(a, ra.ptr), theirs(b, rb.ptr);
    if (ours != theirs && !(std::isnan(v) && ours.find("nan") != std::string::npos))
        failures++, std::printf("to_chars(%a): %s, want %s\n", v, ours.c_str(), theirs.c_str());
    double back = 0;
    auto rf = std::__compat_cc::parse(b, rb.ptr, back);
    if (!std::isnan(v) && (rf.ec != std::errc{} || rf.ptr != rb.ptr || std::bit_cast<std::uint64_t>(back) != std::bit_cast<std::uint64_t>(v)))
        failures++, std::printf("from_chars(%s): %a, want %a\n", theirs.c_str(), back, v);
}

static void check_float(float v) {
    char a[64], b[64];
    auto ra = std::__compat_cc::shortest_float(a, a + sizeof a, v);
    auto rb = std::to_chars(b, b + sizeof b, v);
    const std::string ours(a, ra.ptr), theirs(b, rb.ptr);
    if (ours != theirs && !std::isnan(v)) failures++, std::printf("to_chars(float %a): %s, want %s\n", v, ours.c_str(), theirs.c_str());
}

#define CHECK(...)                                                                                                     \
    do {                                                                                                               \
        const std::string ours = std::__compat_fmt::format(__VA_ARGS__), theirs = std::format(__VA_ARGS__);           \
        if (ours != theirs) failures++, std::printf("format(%s): \"%s\", want \"%s\"\n", #__VA_ARGS__, ours.c_str(), theirs.c_str()); \
    } while (0)

int main() {
    for (double v : {0.0, -0.0, 1.0, 0.1, 0.3, 1e20, 1e21, 1e22, 1e23, 1e-7, 1e-5, 100000.0, 123456789012345678.0, 5e-324,
                     1.7976931348623157e308, 2.5, -3.75, 1.0 / 3, 299792458.0, 0.000123, double(INFINITY), -double(INFINITY)})
        check_double(v);
    std::mt19937_64 rng(1);
    for (int i = 0; i < 200000; i++) {
        check_double(std::bit_cast<double>(rng()));
        check_double(double(rng() % 2000000) / double(1 + rng() % 1000));
        check_float(std::bit_cast<float>(std::uint32_t(rng())));
        check_float(float(rng() % 100000) / 100.0f);
    }
    double v = 0;
    const std::string plus = "+1", space = " 1", hex = "0x10";
    if (std::__compat_cc::parse(plus.data(), plus.data() + 2, v).ec == std::errc{}) failures++, std::puts("from_chars(+1) parsed");
    if (std::__compat_cc::parse(space.data(), space.data() + 2, v).ec == std::errc{}) failures++, std::puts("from_chars( 1) parsed");
    auto r = std::__compat_cc::parse(hex.data(), hex.data() + 4, v);
    if (r.ec != std::errc{} || r.ptr != hex.data() + 1 || v != 0) failures++, std::puts("from_chars(0x10)");

    const std::string s = "text";
    const std::string_view sv = "view";
    CHECK("{}", 42);
    CHECK("{} {} {}", -5, 7u, INT64_MAX);
    CHECK("{}", 0.1);
    CHECK("{}", 1e20);
    CHECK("{}", 1e-7);
    CHECK("{}", 100000.0);
    CHECK("{}", 0.1f);
    CHECK("{} {}", true, 'c');
    CHECK("{} {} {}", "lit", s, sv);
    CHECK("{:.1f} {:.1f} {:.1f}", 1.25, 2.35, -0.05);
    CHECK("{:g} {:g} {:g}", 0.0001, 1e20, 123456789.0);
    CHECK("{:x} {:016x} {:#x} {:X}", 255, 0xdeadbeefull, 255, 255);
    CHECK("{:.2f} {:.0f} {:.0f}", 3.14159, 2.5, 3.5);
    CHECK("[{:>8}] [{:<5}] [{:^7}]", "ab", 12, "mid");
    CHECK("{:08.3f} {:+} {:5}|", -3.14159, 5, "x");
    CHECK("{{}} {{{}}}", 1);
    CHECK("{:b} {:.3}", 5, "abcdef");
    CHECK("{:*>6} {:06}", 42, -42);
    CHECK("{0} {1} {0}", "a", "b");
    std::printf(failures ? "compat_test: %d failures\n" : "compat_test: ok\n", failures);
    return failures != 0;
}
