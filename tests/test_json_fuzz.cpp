// ============================================================
// JSON fuzz tests for parsers that read hand-editable files.
//
//   - random numeric values must be clamped to the contract bounds and
//     survive a JSON round-trip;
//   - random JSON value types must either parse into a valid object or
//     throw std::exception (callers catch it and report import failure);
//   - random text fed to the language table parser must either parse or
//     throw std::runtime_error.
//
// Seeds are fixed so a failure is reproducible.
// ============================================================

#include <gtest/gtest.h>

#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "common/Action.hpp"
#include "common/ClickerParams.hpp"
#include "common/Config.hpp"
#include "common/Hotkey.hpp"
#include "common/KeyboardParams.hpp"
#include "common/LangTable.hpp"
#include "common/Types.hpp"

#include "test_fuzz_config.hpp"

namespace {

constexpr int kMaxCoord = 32767;
constexpr int kMaxDurationMs = 3600000;
constexpr int kMaxWheelSteps = 100;

int randomInt32(std::mt19937 &rng) {
    static constexpr int kValues[] = {
            0,
            1,
            -1,
            2,
            5,
            10,
            50,
            100,
            200,
            1000,
            5000,
            86400,
            999999,
            1000000,
            -32767,
            32767,
            -32768,
            60000,
            100000000,
            std::numeric_limits<int>::min(),
            std::numeric_limits<int>::max(),
    };
    return kValues[rng() % std::size(kValues)];
}

nlohmann::json randomNumber(std::mt19937 &rng) {
    if ((rng() % 4u) == 0u) {
        static constexpr double kDoubles[] = {0.0, 0.5, 1.5, -1.5, 1e12, -1e12, 1e300, -1e300};
        return kDoubles[rng() % std::size(kDoubles)];
    }
    return randomInt32(rng);
}

nlohmann::json randomJsonValue(std::mt19937 &rng) {
    switch (rng() % 8u) {
        case 0:
            return nullptr;
        case 1:
            return (rng() % 2u) == 0u;
        case 2:
            return randomInt32(rng);
        case 3:
            return randomNumber(rng);
        case 4: {
            static constexpr const char *kStrings[] = {
                    "",
                    "Left",
                    "Right",
                    "MouseClick",
                    "KeyboardPress",
                    "Unknown",
                    "Ctrl",
                    "?",
                    "123",
            };
            return kStrings[rng() % std::size(kStrings)];
        }
        case 5: {
            nlohmann::json arr = nlohmann::json::array();
            arr.push_back(1);
            arr.push_back("x");
            return arr;
        }
        case 6: {
            nlohmann::json obj = nlohmann::json::object();
            obj["k"] = 1;
            return obj;
        }
        default:
            return randomInt32(rng);
    }
}

nlohmann::json validHotkeyJson() {
    nlohmann::json h = nlohmann::json::object();
    h["modifiers"] = nlohmann::json::array({"Ctrl", "Shift"});
    h["vk"] = "A";
    return h;
}

const char *randomActionType(std::mt19937 &rng) {
    static constexpr const char *kTypes[] = {
            "MouseMove",
            "MouseClick",
            "MouseWheel",
            "Keyboard",
            "KeyboardPress",
            "MouseDown",
            "MouseUp",
            "Delay",
    };
    return kTypes[rng() % std::size(kTypes)];
}

const char *randomButton(std::mt19937 &rng) {
    static constexpr const char *kNames[] = {"Left", "Right", "Middle", "Side1", "Side2"};
    return kNames[rng() % std::size(kNames)];
}

const char *randomWheelDirection(std::mt19937 &rng) {
    static constexpr const char *kNames[] = {"Up", "Down", "Left", "Right"};
    return kNames[rng() % std::size(kNames)];
}

const char *randomKeyEvent(std::mt19937 &rng) {
    static constexpr const char *kNames[] = {"Down", "Up"};
    return kNames[rng() % std::size(kNames)];
}

const char *randomClickType(std::mt19937 &rng) {
    static constexpr const char *kNames[] = {
            "Left",
            "Right",
            "Middle",
            "Double",
            "WheelUp",
            "WheelDown",
            "WheelLeft",
            "WheelRight",
            "Side1",
            "Side2",
    };
    return kNames[rng() % std::size(kNames)];
}

bool isKnownActionType(const ActionType t) {
    for (const auto &entry : kActionTypeEntries) { // NOLINT(*-use-anyofallof)
        if (entry.value == t) return true;
    }
    return false;
}

bool isPlaybackSpeed(const double speed) {
    for (const double step : kPlaybackSpeeds) { // NOLINT(*-use-anyofallof)
        if (speed == step) return true;
    }
    return false;
}

void expectActionBounds(const Action &a, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(a.delayMs, 0);
    EXPECT_LE(a.delayMs, kMaxDurationMs);
    EXPECT_GE(a.holdMs, 0);
    EXPECT_LE(a.holdMs, kMaxDurationMs);
    EXPECT_GE(a.x, -kMaxCoord);
    EXPECT_LE(a.x, kMaxCoord);
    EXPECT_GE(a.y, -kMaxCoord);
    EXPECT_LE(a.y, kMaxCoord);
    EXPECT_GE(a.wheelSteps, 1);
    EXPECT_LE(a.wheelSteps, kMaxWheelSteps);
}

void expectRunBounds(const RunSpec &r, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(r.durationSec, kRunDurationSecMin);
    EXPECT_LE(r.durationSec, kRunDurationSecMax);
    EXPECT_GE(r.count, kRunCountMin);
    EXPECT_LE(r.count, kRunCountMax);
    EXPECT_GE(r.startDelayMs, kRunStartDelayMsMin);
    EXPECT_LE(r.startDelayMs, kRunStartDelayMsMax);
}

void expectScreenBounds(const ScreenSpec &s, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(s.width, kScreenDimMin);
    EXPECT_LE(s.width, kScreenDimMax);
    EXPECT_GE(s.height, kScreenDimMin);
    EXPECT_LE(s.height, kScreenDimMax);
    EXPECT_GE(s.dpi, kScreenDpiMin);
    EXPECT_LE(s.dpi, kScreenDpiMax);
}

void expectClickerBounds(const ClickerParams &p, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(p.x, -kMaxCoord);
    EXPECT_LE(p.x, kMaxCoord);
    EXPECT_GE(p.y, -kMaxCoord);
    EXPECT_LE(p.y, kMaxCoord);
    EXPECT_GE(p.wheelSteps, 1);
    EXPECT_LE(p.wheelSteps, 10);
    EXPECT_GE(p.intervalMs, 10);
    EXPECT_LE(p.intervalMs, 60000);
    EXPECT_GE(p.holdMs, 5);
    EXPECT_LE(p.holdMs, 200);
    expectRunBounds(p.run, caseNo);
}

void expectKeyboardBounds(const KeyboardParams &p, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(p.intervalMs, 10);
    EXPECT_LE(p.intervalMs, 60000);
    EXPECT_GE(p.holdMs, 5);
    EXPECT_LE(p.holdMs, 200);
    expectRunBounds(p.run, caseNo);
}

void expectConfigBounds(const Config &c, const int caseNo) {
    SCOPED_TRACE(caseNo);
    EXPECT_GE(c.timerHybridSpinMs, kTimerHybridSpinMsMin);
    EXPECT_LE(c.timerHybridSpinMs, kTimerHybridSpinMsMax);
    EXPECT_GE(c.recordMoveIntervalMs, kRecordMoveIntervalMsMin);
    EXPECT_LE(c.recordMoveIntervalMs, kRecordMoveIntervalMsMax);
    EXPECT_GE(c.recordStartDelayMs, kRecordStartDelayMsMin);
    EXPECT_LE(c.recordStartDelayMs, kRecordStartDelayMsMax);
    EXPECT_GE(c.recordMaxActions, kRecordMaxActionsMin);
    EXPECT_LE(c.recordMaxActions, kRecordMaxActionsMax);
    EXPECT_TRUE(isPlaybackSpeed(c.playbackSpeed));
    EXPECT_EQ(c.hotkeyEnabled.size(), static_cast<std::size_t>(kHotkeyCount));
}

// ---------------------------------------------------------------------------

TEST(JsonFuzz, ActionNumericValuesClampAndRoundTrip) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kActionNumericSeed);
    for (int caseNo = 0; caseNo < fuzzcfg::kActionNumericCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kActionNumericSeed, caseNo));
        nlohmann::json j = nlohmann::json::object();
        j["type"] = randomActionType(rng);
        j["relative"] = (rng() % 2u) == 0u;
        j["x"] = randomNumber(rng);
        j["y"] = randomNumber(rng);
        j["delayMs"] = randomNumber(rng);
        j["holdMs"] = randomNumber(rng);
        j["steps"] = randomNumber(rng);
        j["button"] = randomButton(rng);
        j["direction"] = randomWheelDirection(rng);
        j["event"] = randomKeyEvent(rng);
        j["key"] = validHotkeyJson();

        const Action a = j.get<Action>();
        expectActionBounds(a, caseNo);

        const Action b = nlohmann::json(a).get<Action>();
        expectActionBounds(b, caseNo);
        EXPECT_EQ(a.type, b.type);
        EXPECT_EQ(a.button, b.button);
        EXPECT_EQ(a.keyEvent, b.keyEvent);
        EXPECT_EQ(a.wheelDirection, b.wheelDirection);
        EXPECT_EQ(a.hotkey.vk, b.hotkey.vk);
    }
}

TEST(JsonFuzz, ActionArbitraryValuesDoNotEscape) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kActionArbitrarySeed);
    static constexpr const char *kFields[] = {
            "type",
            "x",
            "y",
            "relative",
            "button",
            "holdMs",
            "direction",
            "steps",
            "key",
            "event",
            "delayMs",
    };
    for (int caseNo = 0; caseNo < fuzzcfg::kActionArbitraryCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kActionArbitrarySeed, caseNo));
        nlohmann::json j = nlohmann::json::object();
        for (const char *field : kFields) {
            if ((rng() % 4u) != 0u) {
                j[field] = randomJsonValue(rng);
            }
        }
        try {
            const Action a = j.get<Action>();
            expectActionBounds(a, caseNo);
            EXPECT_TRUE(isKnownActionType(a.type));
        } catch (const std::exception &) {
            // wrong-typed fields are reported to the caller as a failed import
        } catch (...) {
            FAIL() << "case " << caseNo << ": non-std exception";
        }
    }
}

TEST(JsonFuzz, ConfigNumericValuesClampAndRoundTrip) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kConfigNumericSeed);
    for (int caseNo = 0; caseNo < fuzzcfg::kConfigNumericCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kConfigNumericSeed, caseNo));
        nlohmann::json j = Config{};
        j["timerHybridSpinMs"] = randomInt32(rng);
        j["recordMoveIntervalMs"] = randomInt32(rng);
        j["recordStartDelayMs"] = randomInt32(rng);
        j["recordMaxActions"] = randomInt32(rng);
        static constexpr double kSpeeds[] = {
                0.0,
                0.1,
                0.25,
                0.37,
                1.0,
                1.37,
                2.8,
                4.0,
                4.5,
                100.0,
                -1.0,
                1e12,
                1e300,
        };
        j["playbackSpeed"] = kSpeeds[rng() % std::size(kSpeeds)];
        j["tabIndex"] = randomInt32(rng);

        nlohmann::json hotkeys = nlohmann::json::array();
        const auto hotkeyCount = rng() % (static_cast<std::uint32_t>(kHotkeyCount) + 3u);
        for (std::uint32_t k = 0; k < hotkeyCount; ++k) {
            hotkeys.push_back(validHotkeyJson());
        }
        j["hotkeys"] = hotkeys;

        nlohmann::json enabled = nlohmann::json::array();
        const auto enabledCount = rng() % (static_cast<std::uint32_t>(kHotkeyCount) + 3u);
        for (std::uint32_t k = 0; k < enabledCount; ++k) {
            enabled.push_back((rng() % 2u) == 0u);
        }
        j["hotkeyEnabled"] = enabled;

        const Config c = j.get<Config>();
        expectConfigBounds(c, caseNo);

        const Config back = nlohmann::json(c).get<Config>();
        expectConfigBounds(back, caseNo);
        EXPECT_EQ(c.timerHybridSpinMs, back.timerHybridSpinMs);
        EXPECT_EQ(c.recordMoveIntervalMs, back.recordMoveIntervalMs);
        EXPECT_EQ(c.recordStartDelayMs, back.recordStartDelayMs);
        EXPECT_EQ(c.recordMaxActions, back.recordMaxActions);
        EXPECT_DOUBLE_EQ(c.playbackSpeed, back.playbackSpeed);
    }
}

TEST(JsonFuzz, ConfigArbitraryValuesDoNotEscape) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kConfigArbitrarySeed);
    static constexpr const char *kKeys[] = {
            "language",
            "timerMode",
            "timerHybridSpinMs",
            "recordMoveIntervalMs",
            "recordIgnoreInjected",
            "recordStartDelayMs",
            "recordMaxActions",
            "playbackSpeed",
            "alwaysOnTop",
            "tabIndex",
            "hotkeys",
            "hotkeyEnabled",
            "window",
            "flags",
    };
    for (int caseNo = 0; caseNo < fuzzcfg::kConfigArbitraryCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kConfigArbitrarySeed, caseNo));
        nlohmann::json j = Config{};
        const auto count = (rng() % 3u) + 1u;
        for (std::uint32_t k = 0; k < count; ++k) {
            j[kKeys[rng() % std::size(kKeys)]] = randomJsonValue(rng);
        }
        try {
            const Config c = j.get<Config>();
            expectConfigBounds(c, caseNo);
        } catch (const std::exception &) {
            // wrong-typed config fields are rejected by ConfigPaths and fall back to defaults
        } catch (...) {
            FAIL() << "case " << caseNo << ": non-std exception";
        }
    }
}

TEST(JsonFuzz, ParamsNumericValuesClampAndRoundTrip) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kParamsNumericSeed);
    for (int caseNo = 0; caseNo < fuzzcfg::kParamsNumericCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kParamsNumericSeed, caseNo));
        nlohmann::json clicker = ClickerParams{};
        clicker["ignorePosition"] = (rng() % 2u) == 0u;
        clicker["x"] = randomInt32(rng);
        clicker["y"] = randomInt32(rng);
        clicker["clickType"] = randomClickType(rng);
        clicker["wheelSteps"] = randomInt32(rng);
        clicker["intervalMs"] = randomInt32(rng);
        clicker["holdMs"] = randomInt32(rng);
        auto &cRun = clicker["run"];
        cRun["durationSec"] = randomInt32(rng);
        cRun["count"] = randomInt32(rng);
        cRun["startDelayMs"] = randomInt32(rng);

        const ClickerParams cp = clicker.get<ClickerParams>();
        expectClickerBounds(cp, caseNo);
        const ClickerParams cpBack = nlohmann::json(cp).get<ClickerParams>();
        expectClickerBounds(cpBack, caseNo);
        EXPECT_EQ(cp.x, cpBack.x);
        EXPECT_EQ(cp.intervalMs, cpBack.intervalMs);

        nlohmann::json keyboard = KeyboardParams{};
        keyboard["intervalMs"] = randomInt32(rng);
        keyboard["holdMs"] = randomInt32(rng);
        auto &kRun = keyboard["run"];
        kRun["durationSec"] = randomInt32(rng);
        kRun["count"] = randomInt32(rng);
        kRun["startDelayMs"] = randomInt32(rng);

        const KeyboardParams kp = keyboard.get<KeyboardParams>();
        expectKeyboardBounds(kp, caseNo);
        const KeyboardParams kpBack = nlohmann::json(kp).get<KeyboardParams>();
        expectKeyboardBounds(kpBack, caseNo);

        nlohmann::json run = RunSpec{};
        run["durationSec"] = randomInt32(rng);
        run["count"] = randomInt32(rng);
        run["startDelayMs"] = randomInt32(rng);
        const RunSpec rs = run.get<RunSpec>();
        expectRunBounds(rs, caseNo);
        const RunSpec rsBack = nlohmann::json(rs).get<RunSpec>();
        expectRunBounds(rsBack, caseNo);

        nlohmann::json screen = ScreenSpec{};
        screen["width"] = randomInt32(rng);
        screen["height"] = randomInt32(rng);
        screen["dpi"] = randomInt32(rng);
        const ScreenSpec ss = screen.get<ScreenSpec>();
        expectScreenBounds(ss, caseNo);
        const ScreenSpec ssBack = nlohmann::json(ss).get<ScreenSpec>();
        expectScreenBounds(ssBack, caseNo);
    }
}

TEST(JsonFuzz, ParamsArbitraryValuesDoNotEscape) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kParamsArbitrarySeed);
    static constexpr const char *kClickerKeys[] = {
            "ignorePosition",
            "x",
            "y",
            "clickType",
            "wheelSteps",
            "intervalMs",
            "holdMs",
            "run",
    };
    static constexpr const char *kKeyboardKeys[] = {"hotkey", "intervalMs", "holdMs", "run"};
    static constexpr const char *kRunKeys[] = {"mode", "durationSec", "count", "startDelayMs"};
    static constexpr const char *kScreenKeys[] = {"width", "height", "dpi"};
    for (int caseNo = 0; caseNo < fuzzcfg::kParamsArbitraryCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kParamsArbitrarySeed, caseNo));
        nlohmann::json clicker = ClickerParams{};
        const auto clickerCount = (rng() % 3u) + 1u;
        for (std::uint32_t k = 0; k < clickerCount; ++k) {
            clicker[kClickerKeys[rng() % std::size(kClickerKeys)]] = randomJsonValue(rng);
        }
        try {
            const ClickerParams p = clicker.get<ClickerParams>();
            expectClickerBounds(p, caseNo);
        } catch (const std::exception &) {
            // malformed types are reported to the caller as a failed import
        } catch (...) {
            FAIL() << "clicker case " << caseNo << ": non-std exception";
        }

        nlohmann::json keyboard = KeyboardParams{};
        const auto keyboardCount = (rng() % 3u) + 1u;
        for (std::uint32_t k = 0; k < keyboardCount; ++k) {
            keyboard[kKeyboardKeys[rng() % std::size(kKeyboardKeys)]] = randomJsonValue(rng);
        }
        try {
            const KeyboardParams p = keyboard.get<KeyboardParams>();
            expectKeyboardBounds(p, caseNo);
        } catch (const std::exception &) {
        } catch (...) {
            FAIL() << "keyboard case " << caseNo << ": non-std exception";
        }

        nlohmann::json run = RunSpec{};
        const auto runCount = (rng() % 3u) + 1u;
        for (std::uint32_t k = 0; k < runCount; ++k) {
            run[kRunKeys[rng() % std::size(kRunKeys)]] = randomJsonValue(rng);
        }
        try {
            const RunSpec p = run.get<RunSpec>();
            expectRunBounds(p, caseNo);
        } catch (const std::exception &) {
        } catch (...) {
            FAIL() << "run case " << caseNo << ": non-std exception";
        }

        nlohmann::json screen = ScreenSpec{};
        const auto screenCount = (rng() % 3u) + 1u;
        for (std::uint32_t k = 0; k < screenCount; ++k) {
            screen[kScreenKeys[rng() % std::size(kScreenKeys)]] = randomJsonValue(rng);
        }
        try {
            const ScreenSpec p = screen.get<ScreenSpec>();
            expectScreenBounds(p, caseNo);
        } catch (const std::exception &) {
        } catch (...) {
            FAIL() << "screen case " << caseNo << ": non-std exception";
        }
    }
}

TEST(JsonFuzz, HotkeyArbitraryValuesStayValid) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kHotkeyArbitrarySeed);
    const unsigned allMods = utils::modifierBitForVk(0x10) | utils::modifierBitForVk(0x11) |
                             utils::modifierBitForVk(0x12) | utils::modifierBitForVk(0x5B) |
                             utils::modifierBitForVk(0x5C);
    for (int caseNo = 0; caseNo < fuzzcfg::kHotkeyArbitraryCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kHotkeyArbitrarySeed, caseNo));
        nlohmann::json h = nlohmann::json::object();
        if ((rng() % 3u) != 0u) h["modifiers"] = randomJsonValue(rng);
        if ((rng() % 3u) != 0u) h["vk"] = randomJsonValue(rng);
        try {
            const Hotkey hk = h.get<Hotkey>();
            EXPECT_EQ(hk.modifiers & ~allMods, 0u);
        } catch (const std::exception &) {
        } catch (...) {
            FAIL() << "case " << caseNo << ": non-std exception";
        }
    }
}

TEST(JsonFuzz, LanguageTableRandomInputOnlyRuntimeError) {
    auto rng = fuzzcfg::makeRng(fuzzcfg::kLangTableRandomSeed);
    static constexpr char kAlphabet[] = "{}[]\":,\\ 0123456789abcdefXYZ_-+\n\t";
    for (int caseNo = 0; caseNo < fuzzcfg::kLangTableRandomCases; ++caseNo) {
        SCOPED_TRACE(fuzzcfg::formatSeedCase(fuzzcfg::kLangTableRandomSeed, caseNo));
        const auto len = static_cast<std::size_t>(rng() % 96u);
        std::string s;
        s.reserve(len);
        for (std::size_t k = 0; k < len; ++k) {
            s.push_back(kAlphabet[rng() % (std::size(kAlphabet) - 1)]);
        }
        try {
            (void)parseLangTable(s);
        } catch (const std::runtime_error &) {
            // expected for malformed input
        } catch (...) {
            FAIL() << "parseLangTable threw something other than std::runtime_error";
        }
    }
}

} // namespace
