// ============================================================
// Recorder normalization: invariant + randomized differential tests.
//
// The oracle below is an independent reference implementation written
// straight from the spec: every action carries an explicit [start, end]
// timeline instead of the production state machine's pending variables.
// Random sequences mix key down/up (with repeats and strays), mouse moves
// (jitter / drag), overlapping buttons, wheel deltas, modifier keys and
// hotkey main keys, plus clock back-steps and >1h gaps.
//
// The targeted regression tests encode the intended semantics and are
// expected to fail until the 4 normalize bugs are fixed.
// ============================================================

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/Action.hpp"
#include "common/Hotkey.hpp"
#include "common/Types.hpp"
#include "modules/RecorderNormalize.hpp"

namespace {

using recorder::NormalizeOptions;
using recorder::RawEvent;
using recorder::RawKind;

constexpr unsigned kVkControl = 0x11; // VK_CONTROL

constexpr int kTestDragThreshold = 2;
constexpr int kTestWheelDelta = 120;
constexpr int kTestMaxDurationMs = 3600000;

[[nodiscard]] constexpr int absInt(const int v) noexcept {
    return v < 0 ? -v : v;
}

RawEvent makeKey(const RawKind kind, const unsigned vk, const std::uint32_t t) {
    return RawEvent{.kind = kind, .vk = vk, .time = t};
}

RawEvent makeMove(const int x, const int y, const std::uint32_t t) {
    return RawEvent{.kind = RawKind::Move, .x = x, .y = y, .time = t};
}

RawEvent makeButton(const RawKind kind, const MouseButton b, const int x, const int y, const std::uint32_t t) {
    return RawEvent{.kind = kind, .x = x, .y = y, .button = b, .time = t};
}

RawEvent makeWheel(const int delta, const std::uint32_t t, const bool horizontal) {
    return RawEvent{.kind = RawKind::Wheel, .wheelDelta = delta, .time = t, .horizontal = horizontal};
}

bool modifierOf(const RawEvent &e, const unsigned mask) {
    if (mask == 0) return false;
    if (e.kind != RawKind::KeyDown && e.kind != RawKind::KeyUp) return false;
    const unsigned bit = utils::modifierBitForVk(e.vk);
    return bit != 0 && (bit & mask) != 0;
}

// ---------------------------------------------------------------------------
// Independent reference implementation: explicit [start, end] timeline per
// action. It shares no state or helper with the production code.
// ---------------------------------------------------------------------------
std::vector<Action> oracleNormalize(const std::vector<RawEvent> &events, const NormalizeOptions &opts) {
    std::vector<Action> out;
    if (events.empty()) return out;

    // -- trim unpaired hotkey modifier residue at both ends --
    std::size_t begin = 0;
    std::size_t end = events.size();
    while (begin < end && events[begin].kind == RawKind::KeyUp && modifierOf(events[begin], opts.startMods)) {
        ++begin;
    }
    while (end > begin) {
        const RawEvent &last = events[end - 1];
        if (!modifierOf(last, opts.stopMods)) break;
        if (last.kind == RawKind::KeyUp) {
            bool hasDown = false;
            for (std::size_t j = begin; j + 1 < end; ++j) {
                if (events[j].kind == RawKind::KeyDown && events[j].vk == last.vk) {
                    hasDown = true;
                    break;
                }
            }
            if (hasDown) break;
        }
        --end;
    }

    bool haveLast = false;
    std::uint32_t lastEnd = 0;

    const auto delayTo = [&](const std::uint32_t start) -> int {
        if (!haveLast) return 0;
        return std::clamp(static_cast<int>(start - lastEnd), 0, kTestMaxDurationMs);
    };

    const auto emitTimed = [&](Action a, const std::uint32_t start, const std::uint32_t endTime) {
        a.delayMs = delayTo(start);
        haveLast = true;
        lastEnd = endTime;
        out.push_back(a);
    };

    const auto emitAt = [&](const Action &a, const std::uint32_t t) { emitTimed(a, t, t); };

    std::optional<Action> pendingKey;
    std::uint32_t pendingKeyTime = 0;

    const auto flushKey = [&] {
        if (!pendingKey) return;
        emitAt(*pendingKey, pendingKeyTime);
        pendingKey.reset();
    };

    const auto emitWithFlushKey = [&](const Action &a, const std::uint32_t t) {
        flushKey();
        emitAt(a, t);
    };

    std::unordered_set<unsigned> downKeys;

    bool havePendingMouse = false;
    bool dragging = false;
    MouseButton pendingButton = MouseButton::Left;
    int pendingX = 0;
    int pendingY = 0;
    std::uint32_t pendingTime = 0;
    std::unordered_set<MouseButton> emittedButtons;

    const auto commitMouse = [&] {
        if (!havePendingMouse || dragging) return;
        emitWithFlushKey(Action{.type = ActionType::MouseDown, .x = pendingX, .y = pendingY, .button = pendingButton},
                         pendingTime);
        emittedButtons.insert(pendingButton);
        dragging = true;
    };

    int wheelPending = 0;
    bool wheelHorizontal = false;
    const auto limitHit = [&] { return opts.maxActions > 0 && static_cast<int>(out.size()) >= opts.maxActions; };

    for (std::size_t i = begin; i < end && !limitHit(); ++i) {
        const RawEvent &e = events[i];

        if (e.kind == RawKind::KeyDown || e.kind == RawKind::KeyUp) {
            if ((opts.startKeyVk != 0 && e.vk == opts.startKeyVk) || (opts.stopKeyVk != 0 && e.vk == opts.stopKeyVk)) {
                continue;
            }
            if (e.kind == RawKind::KeyDown) {
                if (!downKeys.insert(e.vk).second) continue;
                commitMouse();
                flushKey();
                pendingKey = Action{.type = ActionType::Keyboard,
                                    .hotkey = Hotkey{.modifiers = 0, .vk = e.vk},
                                    .keyEvent = KeyEventType::Down};
                pendingKeyTime = e.time;
                continue;
            }
            if (downKeys.erase(e.vk) == 0) continue;
            commitMouse();
            if (pendingKey && pendingKey->hotkey.vk == e.vk) {
                const auto hold = static_cast<int>(e.time - pendingKeyTime);
                if (hold >= 0 && hold <= kTestMaxDurationMs) {
                    Action press = *pendingKey;
                    press.type = ActionType::KeyboardPress;
                    press.holdMs = hold;
                    press.delayMs = delayTo(pendingKeyTime);
                    haveLast = true;
                    lastEnd = e.time;
                    pendingKey.reset();
                    out.push_back(press);
                    continue;
                }
            }
            flushKey();
            emitWithFlushKey(Action{.type = ActionType::Keyboard,
                                    .hotkey = Hotkey{.modifiers = 0, .vk = e.vk},
                                    .keyEvent = KeyEventType::Up},
                             e.time);
            continue;
        }

        if (e.kind == RawKind::Move) {
            if (havePendingMouse && !dragging) {
                if (absInt(e.x - pendingX) <= kTestDragThreshold && absInt(e.y - pendingY) <= kTestDragThreshold) {
                    continue;
                }
                commitMouse();
            }
            emitWithFlushKey(Action{.type = ActionType::MouseMove, .x = e.x, .y = e.y}, e.time);
            continue;
        }

        if (e.kind == RawKind::ButtonDown) {
            if (havePendingMouse) {
                commitMouse();
                emitWithFlushKey(Action{.type = ActionType::MouseDown, .x = e.x, .y = e.y, .button = e.button}, e.time);
                emittedButtons.insert(e.button);
                continue;
            }
            havePendingMouse = true;
            dragging = false;
            pendingButton = e.button;
            pendingX = e.x;
            pendingY = e.y;
            pendingTime = e.time;
            continue;
        }

        if (e.kind == RawKind::ButtonUp) {
            if (havePendingMouse && e.button == pendingButton) {
                const bool moved = dragging || absInt(e.x - pendingX) > kTestDragThreshold ||
                                   absInt(e.y - pendingY) > kTestDragThreshold;
                if (moved) {
                    if (!dragging) {
                        emitWithFlushKey(Action{.type = ActionType::MouseDown,
                                                .x = pendingX,
                                                .y = pendingY,
                                                .button = pendingButton},
                                         pendingTime);
                    }
                    emitWithFlushKey(Action{.type = ActionType::MouseUp, .x = e.x, .y = e.y, .button = e.button}, e.time);
                } else {
                    flushKey();
                    const auto hold = static_cast<int>(e.time - pendingTime);
                    if (hold >= 0 && hold <= kTestMaxDurationMs) {
                        Action click{.type = ActionType::MouseClick,
                                     .x = pendingX,
                                     .y = pendingY,
                                     .button = pendingButton};
                        click.holdMs = hold;
                        click.delayMs = delayTo(pendingTime);
                        haveLast = true;
                        lastEnd = e.time;
                        out.push_back(click);
                    } else {
                        emitWithFlushKey(Action{.type = ActionType::MouseDown,
                                                .x = pendingX,
                                                .y = pendingY,
                                                .button = pendingButton},
                                         pendingTime);
                        emitWithFlushKey(Action{.type = ActionType::MouseUp, .x = e.x, .y = e.y, .button = e.button},
                                         e.time);
                    }
                }
                havePendingMouse = false;
                dragging = false;
                emittedButtons.erase(pendingButton);
                continue;
            }
            if (emittedButtons.erase(e.button) > 0) {
                emitWithFlushKey(Action{.type = ActionType::MouseUp, .x = e.x, .y = e.y, .button = e.button}, e.time);
            }
            continue;
        }

        if (e.kind == RawKind::Wheel) {
            commitMouse();
            if (wheelHorizontal != e.horizontal && wheelPending != 0) wheelPending = 0;
            wheelHorizontal = e.horizontal;
            wheelPending += e.wheelDelta;
            while (absInt(wheelPending) >= kTestWheelDelta) {
                const int notches = wheelPending / kTestWheelDelta;
                wheelPending -= notches * kTestWheelDelta;
                const bool positive = notches > 0;
                const WheelDirection dir = wheelHorizontal
                                                   ? (positive ? WheelDirection::Right : WheelDirection::Left)
                                                   : (positive ? WheelDirection::Up : WheelDirection::Down);
                emitWithFlushKey(
                        Action{.type = ActionType::MouseWheel, .wheelDirection = dir, .wheelSteps = absInt(notches)},
                        e.time);
                if (limitHit()) return out;
            }
        }
    }

    if (opts.maxActions <= 0 || static_cast<int>(out.size()) < opts.maxActions) flushKey();
    return out;
}

bool sameAction(const Action &a, const Action &b) {
    return a.type == b.type && a.x == b.x && a.y == b.y && a.relative == b.relative && a.button == b.button &&
           a.holdMs == b.holdMs && a.wheelDirection == b.wheelDirection && a.wheelSteps == b.wheelSteps &&
           a.hotkey.modifiers == b.hotkey.modifiers && a.hotkey.vk == b.hotkey.vk && a.keyEvent == b.keyEvent &&
           a.delayMs == b.delayMs;
}

std::string describeEvent(const RawEvent &e) {
    std::ostringstream os;
    os << "RawEvent{kind=" << static_cast<int>(e.kind) << ", x=" << e.x << ", y=" << e.y
       << ", button=" << static_cast<int>(e.button) << ", vk=" << e.vk << ", wheelDelta=" << e.wheelDelta
       << ", time=" << e.time << ", horizontal=" << (e.horizontal ? "true" : "false") << "}";
    return os.str();
}

std::string describeAction(const Action &a) {
    std::ostringstream os;
    os << "Action{type=" << static_cast<int>(a.type) << ", x=" << a.x << ", y=" << a.y
       << ", relative=" << (a.relative ? "true" : "false") << ", button=" << static_cast<int>(a.button)
       << ", holdMs=" << a.holdMs << ", wheelDirection=" << static_cast<int>(a.wheelDirection)
       << ", wheelSteps=" << a.wheelSteps << ", hotkey={mods=" << a.hotkey.modifiers << ", vk=" << a.hotkey.vk
       << "}, keyEvent=" << static_cast<int>(a.keyEvent) << ", delayMs=" << a.delayMs << "}";
    return os.str();
}

// Random case generator shared by the differential and property tests.
void generateCase(std::mt19937 &rng, NormalizeOptions &opts, std::vector<RawEvent> &events) {
    opts = NormalizeOptions{};
    events.clear();

    static constexpr unsigned kMods[] = {hk::kModCtrl, hk::kModShift, hk::kModAlt, hk::kModWin};
    for (const unsigned bit : kMods) {
        if (rng() % 4u == 0) opts.startMods |= bit;
        if (rng() % 4u == 0) opts.stopMods |= bit;
    }
    static constexpr unsigned kMainKeys[] = {0u, 0x72u, 0x73u};
    opts.startKeyVk = kMainKeys[rng() % std::size(kMainKeys)];
    opts.stopKeyVk = kMainKeys[rng() % std::size(kMainKeys)];
    opts.maxActions = 0;

    static constexpr unsigned kVks[] = {0x41u, 0x42u, 0x43u, 0x44u, 0x20u, 0x10u,
                                        0x11u, 0x12u, 0x5Bu, 0x72u, 0x73u, 0x74u};
    static constexpr MouseButton kButtons[] = {MouseButton::Left, MouseButton::Right, MouseButton::Middle,
                                               MouseButton::Side1, MouseButton::Side2};
    static constexpr int kDeltas[] = {-240, -120, -60, 60, 120, 240};
    constexpr std::size_t kButtonCount = std::size(kButtons);

    const auto count = 1 + static_cast<int>(rng() % 64u);
    auto t = static_cast<std::uint32_t>(rng() % 1000u);
    auto cursorX = static_cast<int>(rng() % 400u) - 200;
    auto cursorY = static_cast<int>(rng() % 400u) - 200;
    std::array<bool, kButtonCount> held{};
    std::array<int, kButtonCount> downX{};
    std::array<int, kButtonCount> downY{};

    for (int i = 0; i < count; ++i) {
        const auto tr = rng() % 100u;
        if (tr < 50) {
            t += std::uint32_t{rng() % 4u};
        } else if (tr < 85) {
            t += std::uint32_t{rng() % 120u};
        } else if (tr < 90) {
            const auto back = static_cast<std::uint32_t>(rng() % 4u);
            if (t >= back) t -= back;
        } else if (tr < 92) {
            t += 3600000u + static_cast<std::uint32_t>(rng() % 5000u);
        } else {
            t += 5u;
        }

        const auto kr = rng() % 100u;
        if (kr < 40) {
            const auto vk = kVks[rng() % std::size(kVks)];
            const auto kind = (rng() % 2u == 0) ? RawKind::KeyDown : RawKind::KeyUp;
            events.push_back(makeKey(kind, vk, t));
        } else if (kr < 60) {
            if (rng() % 3u != 0) {
                cursorX += static_cast<int>(rng() % 17u) - 8;
                cursorY += static_cast<int>(rng() % 17u) - 8;
            } else {
                cursorX += static_cast<int>(rng() % 5u) - 2;
                cursorY += static_cast<int>(rng() % 5u) - 2;
            }
            events.push_back(makeMove(cursorX, cursorY, t));
        } else if (kr < 85) {
            const auto bi = rng() % std::size(kButtons);
            const auto btn = kButtons[bi];
            if (held[bi] ? (rng() % 4u == 0) : (rng() % 4u != 0)) {
                int bx = cursorX;
                int by = cursorY;
                if (rng() % 2u == 0) {
                    bx += static_cast<int>(rng() % 9u) - 4;
                    by += static_cast<int>(rng() % 9u) - 4;
                }
                held[bi] = true;
                downX[bi] = bx;
                downY[bi] = by;
                events.push_back(makeButton(RawKind::ButtonDown, btn, bx, by, t));
            } else {
                held[bi] = false;
                int bx = cursorX;
                int by = cursorY;
                if (rng() % 5u != 0) {
                    bx = downX[bi] + static_cast<int>(rng() % 3u) - 1;
                    by = downY[bi] + static_cast<int>(rng() % 3u) - 1;
                }
                events.push_back(makeButton(RawKind::ButtonUp, btn, bx, by, t));
            }
        } else {
            events.push_back(makeWheel(kDeltas[rng() % std::size(kDeltas)], t, (rng() % 2u == 0)));
        }
    }
}

// ---------------------------------------------------------------------------
// Targeted regression cases (red until the 4 normalize bugs are fixed).
// ---------------------------------------------------------------------------

TEST(RecorderNormalizeRegression, HoldKeyThenClickStaysInOrder) {
    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, 65, 0),
            makeButton(RawKind::ButtonDown, MouseButton::Left, 100, 100, 100),
            makeButton(RawKind::ButtonUp, MouseButton::Left, 100, 100, 150),
            makeKey(RawKind::KeyUp, 65, 200),
    };

    const auto actions = recorder::normalize(events, NormalizeOptions{});
    ASSERT_EQ(actions.size(), 3u);

    EXPECT_EQ(actions[0].type, ActionType::Keyboard);
    EXPECT_EQ(actions[0].keyEvent, KeyEventType::Down);
    EXPECT_EQ(actions[0].delayMs, 0);

    EXPECT_EQ(actions[1].type, ActionType::MouseClick);
    EXPECT_EQ(actions[1].delayMs, 100);
    EXPECT_EQ(actions[1].holdMs, 50);

    EXPECT_EQ(actions[2].type, ActionType::Keyboard);
    EXPECT_EQ(actions[2].keyEvent, KeyEventType::Up);
    EXPECT_EQ(actions[2].delayMs, 50);
}

TEST(RecorderNormalizeRegression, SecondButtonDownEmitsFirstPressFirst) {
    const std::vector<RawEvent> events{
            makeButton(RawKind::ButtonDown, MouseButton::Left, 10, 10, 0),
            makeButton(RawKind::ButtonDown, MouseButton::Right, 20, 20, 50),
            makeButton(RawKind::ButtonUp, MouseButton::Left, 10, 10, 100),
            makeButton(RawKind::ButtonUp, MouseButton::Right, 20, 20, 150),
    };

    const auto actions = recorder::normalize(events, NormalizeOptions{});
    ASSERT_EQ(actions.size(), 4u);

    EXPECT_EQ(actions[0].type, ActionType::MouseDown);
    EXPECT_EQ(actions[0].button, MouseButton::Left);
    EXPECT_EQ(actions[0].x, 10);
    EXPECT_EQ(actions[0].y, 10);
    EXPECT_EQ(actions[0].delayMs, 0);

    EXPECT_EQ(actions[1].type, ActionType::MouseDown);
    EXPECT_EQ(actions[1].button, MouseButton::Right);
    EXPECT_EQ(actions[1].x, 20);
    EXPECT_EQ(actions[1].delayMs, 50);

    EXPECT_EQ(actions[2].type, ActionType::MouseUp);
    EXPECT_EQ(actions[2].button, MouseButton::Left);
    EXPECT_EQ(actions[2].delayMs, 50);

    EXPECT_EQ(actions[3].type, ActionType::MouseUp);
    EXPECT_EQ(actions[3].button, MouseButton::Right);
    EXPECT_EQ(actions[3].delayMs, 50);
}

TEST(RecorderNormalizeRegression, KeyUpDuringMousePressKeepsOrder) {
    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, 65, 0),
            makeButton(RawKind::ButtonDown, MouseButton::Left, 100, 100, 100),
            makeKey(RawKind::KeyUp, 65, 120),
            makeButton(RawKind::ButtonUp, MouseButton::Left, 100, 100, 150),
    };

    const auto actions = recorder::normalize(events, NormalizeOptions{});
    ASSERT_EQ(actions.size(), 4u);

    EXPECT_EQ(actions[0].type, ActionType::Keyboard);
    EXPECT_EQ(actions[0].keyEvent, KeyEventType::Down);
    EXPECT_EQ(actions[1].type, ActionType::MouseDown);
    EXPECT_EQ(actions[1].delayMs, 100);
    EXPECT_EQ(actions[2].type, ActionType::Keyboard);
    EXPECT_EQ(actions[2].keyEvent, KeyEventType::Up);
    EXPECT_EQ(actions[2].delayMs, 20);
    EXPECT_EQ(actions[3].type, ActionType::MouseUp);
    EXPECT_EQ(actions[3].delayMs, 30);
}

TEST(RecorderNormalizeRegression, HeadModifierPairIsKept) {
    NormalizeOptions opts;
    opts.startMods = hk::kModCtrl;

    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, kVkControl, 0),
            makeKey(RawKind::KeyUp, kVkControl, 10),
            makeKey(RawKind::KeyDown, 65, 20),
            makeKey(RawKind::KeyUp, 65, 30),
    };

    const auto actions = recorder::normalize(events, opts);
    ASSERT_EQ(actions.size(), 2u);
    EXPECT_EQ(actions[0].type, ActionType::KeyboardPress);
    EXPECT_EQ(actions[0].hotkey.vk, kVkControl);
    EXPECT_EQ(actions[0].holdMs, 10);
    EXPECT_EQ(actions[1].type, ActionType::KeyboardPress);
    EXPECT_EQ(actions[1].delayMs, 10);
}

TEST(RecorderNormalizeRegression, TailTrimKeepsPairedModifierAroundAction) {
    NormalizeOptions opts;
    opts.stopMods = hk::kModCtrl;

    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, kVkControl, 0),
            makeKey(RawKind::KeyDown, 65, 10),
            makeKey(RawKind::KeyUp, 65, 20),
            makeKey(RawKind::KeyUp, kVkControl, 30),
    };

    const auto actions = recorder::normalize(events, opts);
    ASSERT_EQ(actions.size(), 3u);
    EXPECT_EQ(actions[0].type, ActionType::Keyboard);
    EXPECT_EQ(actions[0].keyEvent, KeyEventType::Down);
    EXPECT_EQ(actions[0].hotkey.vk, kVkControl);
    EXPECT_EQ(actions[1].type, ActionType::KeyboardPress);
    EXPECT_EQ(actions[1].hotkey.vk, 65u);
    EXPECT_EQ(actions[2].type, ActionType::Keyboard);
    EXPECT_EQ(actions[2].keyEvent, KeyEventType::Up);
    EXPECT_EQ(actions[2].hotkey.vk, kVkControl);
}

TEST(RecorderNormalizeRegression, TailTrimStripsOnlyUnpairedStopModifier) {
    NormalizeOptions opts;
    opts.stopMods = hk::kModCtrl;

    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, kVkControl, 0),
            makeKey(RawKind::KeyUp, kVkControl, 10),
            makeKey(RawKind::KeyDown, kVkControl, 20), // stop hotkey's Ctrl press, release never captured
    };

    const auto actions = recorder::normalize(events, opts);
    ASSERT_EQ(actions.size(), 1u);
    EXPECT_EQ(actions[0].type, ActionType::KeyboardPress);
    EXPECT_EQ(actions[0].hotkey.vk, kVkControl);
    EXPECT_EQ(actions[0].holdMs, 10);
}

TEST(RecorderNormalizeRegression, DelayMsIsClampedToExportRange) {
    const std::vector<RawEvent> events{
            makeKey(RawKind::KeyDown, 65, 0),
            makeKey(RawKind::KeyUp, 65, 10),
            makeKey(RawKind::KeyDown, 66, 5000000),
            makeKey(RawKind::KeyUp, 66, 5000010),
    };

    const auto actions = recorder::normalize(events, NormalizeOptions{});
    ASSERT_EQ(actions.size(), 2u);
    EXPECT_EQ(actions[1].type, ActionType::KeyboardPress);
    EXPECT_EQ(actions[1].delayMs, 3600000); // clamped to the same bound fromJson enforces
}

// ---------------------------------------------------------------------------
// Randomized differential test against the independent oracle.
// ---------------------------------------------------------------------------

TEST(RecorderNormalizeDiff, RandomEventsMatchOracle) {
    // NOLINTNEXTLINE(cert-msc51-cpp) -- fixed seed keeps a failure reproducible
    std::mt19937 rng(0x5EED1234u);
    constexpr int kCases = 20000;

    for (int caseNo = 0; caseNo < kCases; ++caseNo) {
        NormalizeOptions opts;
        std::vector<RawEvent> events;
        generateCase(rng, opts, events);

        const auto got = recorder::normalize(events, opts);
        const auto want = oracleNormalize(events, opts);

        bool ok = got.size() == want.size();
        std::size_t firstDiff = 0;
        if (ok) {
            for (std::size_t i = 0; i < got.size(); ++i) {
                if (!sameAction(got[i], want[i])) {
                    ok = false;
                    firstDiff = i;
                    break;
                }
            }
        }

        if (!ok) {
            std::ostringstream msg;
            msg << "case " << caseNo << " (seed=0x5EED1234u): got " << got.size() << " action(s), oracle says "
                << want.size() << " action(s)";
            if (got.size() == want.size()) msg << ", first differing index " << firstDiff;
            msg << "\nopts: startKeyVk=" << opts.startKeyVk << " stopKeyVk=" << opts.stopKeyVk
                << " startMods=" << opts.startMods << " stopMods=" << opts.stopMods << "\nevents:\n";
            for (const auto &e : events) msg << "  " << describeEvent(e) << "\n";
            msg << "got:\n";
            for (const auto &a : got) msg << "  " << describeAction(a) << "\n";
            msg << "oracle:\n";
            for (const auto &a : want) msg << "  " << describeAction(a) << "\n";
            FAIL() << msg.str();
        }
    }
}

// ---------------------------------------------------------------------------
// Output invariants: bounds and JSON round-trip stability.
// ---------------------------------------------------------------------------

TEST(RecorderNormalizeProps, RandomOutputRespectsBoundsAndJsonRoundTrip) {
    // NOLINTNEXTLINE(cert-msc51-cpp) -- fixed seed keeps a failure reproducible
    std::mt19937 rng(0xBADC0DEu);
    constexpr int kCases = 20000;

    for (int caseNo = 0; caseNo < kCases; ++caseNo) {
        NormalizeOptions opts;
        std::vector<RawEvent> events;
        generateCase(rng, opts, events);

        const auto actions = recorder::normalize(events, opts);
        for (std::size_t i = 0; i < actions.size(); ++i) {
            const Action &a = actions[i];
            EXPECT_GE(a.delayMs, 0) << "case " << caseNo << " action " << i;
            EXPECT_LE(a.delayMs, kTestMaxDurationMs) << "case " << caseNo << " action " << i;
            EXPECT_GE(a.holdMs, 0) << "case " << caseNo << " action " << i;
            EXPECT_LE(a.holdMs, kTestMaxDurationMs) << "case " << caseNo << " action " << i;

            nlohmann::json j = a;
            const Action back = j.get<Action>();
            ASSERT_TRUE(sameAction(a, back)) << "JSON round-trip changed case " << caseNo << " action " << i
                                             << ": " << describeAction(a) << " -> " << describeAction(back);
        }
    }
}

} // namespace
