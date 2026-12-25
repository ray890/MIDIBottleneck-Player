// Appended by uitime.js to its copy of ui_tests.cpp (inside that file's namespace). "midibn-ui-tests-timed --split":
// the same values test_digits formats, done once by the product's code alone and once by the test's reference code
// alone; then what one refresh of the statistics costs in the product, and a check that sums every result's characters.
uint64_t g_sum = 0;
void keep(const std::string& s) { for (char ch : s) g_sum = (g_sum ^ static_cast<unsigned char>(ch)) * 1099511628211ull; }

double split_now()
{
    timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// side 0: the values only (the loop's own cost), 1: product, 2: the test's reference code
void digits_side(int side)
{
    format::NumberCulture en;
    auto integers = [&](int64_t v) {
        if (side == 0) { g_sum += static_cast<uint64_t>(v); return; }
        if (side == 1) { keep(format::format_n0(v, en)); keep(format::format_n0(v, en)); keep(format::format_integer(v)); }
        else { keep(old_ref::format_n0(v, en)); keep(old_ref::format_n0(v, en)); keep(old_ref::format_integer(v)); }
    };
    auto padded = [&](int32_t v, int width) {
        if (side == 0) { g_sum += static_cast<uint64_t>(v + width); return; }
        if (side == 1) { char buffer[64]; keep(std::string(buffer, format::digits::put_padded(buffer, v, width))); }
        else keep(old_ref::pad_int(v, width));
    };
    for (int64_t v = -200000; v <= 200000; ++v) integers(v);
    uint64_t state = 20261217u;
    for (int i = 0; i < 2000000; ++i) integers(random_width_value(state));
    for (int32_t v = -20000; v <= 20000; ++v) for (int width = 0; width <= 6; ++width) padded(v, width);
    for (int i = 0; i < 1000000; ++i) {
        const int32_t v = static_cast<int32_t>(static_cast<uint32_t>(splitmix64(state)));
        padded(v, static_cast<int>(splitmix64(state) % 14));
    }
    for (int i = 0; i < 1000000; ++i) {
        int64_t us = random_width_value(state);
        if (side == 0) g_sum += static_cast<uint64_t>(us);
        else keep(side == 1 ? format::format_time(us) : old_ref::format_time(us));
    }
}

// test_digits' last part: format_n and format_trimmed over 600,020 doubles (side 1: product, 2: reference code)
void decimals_side(int side)
{
    format::NumberCulture en;
    format::NumberCulture de;
    de.decimal_separator = ",";
    de.group_separator = ".";
    uint64_t state = 99;
    for (int i = 0; i < 600020; ++i) {
        double d;
        if (i % 2 == 0) { const uint64_t bits = splitmix64(state); std::memcpy(&d, &bits, sizeof d); }
        else d = static_cast<double>(random_width_value(state)) / static_cast<double>(1ull << (splitmix64(state) % 40));
        const int decimals = i % 9;
        if (side == 1) { keep(format::format_n(d, decimals, en)); keep(format::format_n(d, 20, de)); keep(format::format_trimmed(d, decimals + 1, en)); }
        else { keep(old_ref::format_n(d, decimals, en)); keep(old_ref::format_n(d, 20, de)); keep(old_ref::format_trimmed(d, decimals + 1, en)); }
    }
}

int uitime_split()
{
    for (int side = 1; side < 3; ++side) {
        g_sum = 0;
        const double start = split_now();
        decimals_side(side);
        std::printf("SPLIT2 %s cpu_s %.2f sum %016llx\n", side == 1 ? "product" : "test-reference", split_now() - start,
            static_cast<unsigned long long>(g_sum));
        std::fflush(stdout);
    }
    const char* names[3] = { "values-only", "product", "test-reference" };
    for (int side = 0; side < 3; ++side) {
        g_sum = 0;
        const double start = split_now();
        digits_side(side);
        std::printf("SPLIT %s cpu_s %.2f sum %016llx\n", names[side], split_now() - start, static_cast<unsigned long long>(g_sum));
    }
    // One refresh of the statistics while playing: two clocks twice, six counts, three one-decimal / three-decimal numbers.
    format::NumberCulture en;
    for (int run = 0; run < 3; ++run) {
        g_sum = 0;
        const int n = 100000;
        double start = split_now();
        for (int i = 0; i < n; ++i) {
            keep(format::format_time(61234567 + i * 16667)); keep(format::format_time(61200000 + i * 16667));
            for (int k = 0; k < 6; ++k) keep(format::format_n0(1234567 + i * 37 + k, en));
        }
        const double whole = split_now() - start;
        start = split_now();
        for (int i = 0; i < n; ++i) {
            keep(format::format_n(12345.678 + i * 0.37, 1, en)); keep(format::format_n(99.0 + (i % 997) * 0.001, 1, en));
            keep(format::format_n((1234 + i % 50000) / 1000.0, 3, en));
        }
        const double decimals = split_now() - start;
        std::printf("REFRESH run %d whole_numbers_us %.3f decimal_numbers_us %.3f sum %016llx\n", run + 1, whole / n * 1e6,
            decimals / n * 1e6, static_cast<unsigned long long>(g_sum));
    }
    // Many different doubles (every exponent a measurement can have, and random bit patterns) through format_n.
    g_sum = 0;
    uint64_t state = 7;
    const double start = split_now();
    for (int i = 0; i < 100000; ++i) {
        const uint64_t bits = splitmix64(state);
        double value;
        std::memcpy(&value, &bits, sizeof value);
        keep(format::format_n(value, static_cast<int>(bits % 4), en));
        keep(format::format_n(static_cast<double>(bits >> 20) / 1048576.0, 2, en));
    }
    std::printf("DOUBLES cpu_s %.2f sum %016llx\n", split_now() - start, static_cast<unsigned long long>(g_sum));
    return 0;
}
