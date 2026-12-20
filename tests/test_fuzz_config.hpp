#pragma once

#include <cstdint>
#include <random>
#include <sstream>
#include <string>

// Central knobs for the randomized tests in test_recorder_normalize_diff.cpp
// and test_json_fuzz.cpp. Seeds are fixed so a failure can be reproduced by
// rerunning the same test; bump a count temporarily for a longer local run.
namespace fuzzcfg {

// ---- tests/test_recorder_normalize_diff.cpp ----

inline constexpr std::uint32_t kNormalizeDiffSeed = 0x5EED1234u;
inline constexpr int kNormalizeDiffCases = 20000;

inline constexpr std::uint32_t kNormalizePropsSeed = 0xBADC0DEu;
inline constexpr int kNormalizePropsCases = 20000;

// ---- tests/test_json_fuzz.cpp ----

inline constexpr std::uint32_t kActionNumericSeed = 0xA11CEu;
inline constexpr int kActionNumericCases = 3000;

inline constexpr std::uint32_t kActionArbitrarySeed = 0xA27CEu;
inline constexpr int kActionArbitraryCases = 3000;

inline constexpr std::uint32_t kConfigNumericSeed = 0xC0FFEEu;
inline constexpr int kConfigNumericCases = 3000;

inline constexpr std::uint32_t kConfigArbitrarySeed = 0xC0A57u;
inline constexpr int kConfigArbitraryCases = 3000;

inline constexpr std::uint32_t kParamsNumericSeed = 0xC11C4Eu;
inline constexpr int kParamsNumericCases = 3000;

inline constexpr std::uint32_t kParamsArbitrarySeed = 0x9A2C4Eu;
inline constexpr int kParamsArbitraryCases = 1500;

inline constexpr std::uint32_t kHotkeyArbitrarySeed = 0x40A7u;
inline constexpr int kHotkeyArbitraryCases = 3000;

inline constexpr std::uint32_t kLangTableRandomSeed = 0x1A2B3Cu;
inline constexpr int kLangTableRandomCases = 3000;

inline std::mt19937 makeRng(const std::uint32_t seed) {
    return std::mt19937(seed);
}

inline std::string formatSeedCase(const std::uint32_t seed, const int caseNo) {
    std::ostringstream out;
    out << "seed=0x" << std::hex << seed << std::dec << " case=" << caseNo;
    return out.str();
}

} // namespace fuzzcfg
