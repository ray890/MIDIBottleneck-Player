// the damaged soundfonts of damaged_font_test.cpp (Windows) and linux-bassmidi/tests/damaged_font_test.cpp: one good soundfont
// cut off at many places, with bytes changed, or replaced by something else.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct Case { std::string name; std::vector<uint8_t> bytes; };
inline std::vector<Case> damaged_fonts(const std::vector<uint8_t>& good)
{
    size_t pdta = 0;
    for (size_t i = 0; i + 4 <= good.size(); ++i) if (!std::memcmp(&good[i], "pdta", 4)) pdta = i;
    std::vector<Case> cases;
    cases.push_back({ "whole", good });
    cases.push_back({ "empty", {} });
    cases.push_back({ "text", std::vector<uint8_t>(5000, 'x') });
    for (int i = 1; i <= 16; ++i) { const size_t n = good.size() * static_cast<size_t>(i) / 17; cases.push_back({ "cut to " + std::to_string(n), std::vector<uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)) }); }
    for (size_t n = pdta; n < good.size(); n += std::max<size_t>(1, (good.size() - pdta) / 24)) cases.push_back({ "cut to " + std::to_string(n), std::vector<uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)) });
    std::vector<uint8_t> zeros = good;   // the size is right, the end was never written
    std::fill(zeros.begin() + static_cast<std::ptrdiff_t>(good.size() / 2), zeros.end(), static_cast<uint8_t>(0));
    cases.push_back({ "second half zeros", zeros });
    unsigned seed = 12345;
    for (int i = 0; i < 60; ++i) {
        std::vector<uint8_t> b = good;
        std::string name = "bytes changed at";
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1103515245u + 12345u;
            const size_t at = pdta + (seed >> 8) % (good.size() - pdta);
            seed = seed * 1103515245u + 12345u;
            b[at] = static_cast<uint8_t>(seed >> 16);
            name += " " + std::to_string(at);
        }
        cases.push_back({ name, b });
    }
    for (size_t at = pdta + 4; at < good.size(); ++at) {   // each byte that is not part of a name, by itself
        if (good[at] >= 32 && good[at] < 127) continue;
        std::vector<uint8_t> b = good;
        b[at] = static_cast<uint8_t>(b[at] ^ 0xFF);
        cases.push_back({ "byte " + std::to_string(at) + " turned over", b });
    }
    return cases;
}
