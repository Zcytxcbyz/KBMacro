#include <gtest/gtest.h>

#include <iterator>
#include <vector>

#include "common/Action.hpp"
#include "common/ActionScale.hpp"
#include "common/CoordAdapt.hpp"
#include "common/Hotkey.hpp"
#include "common/Types.hpp"

// One row per action type: what the rest of the program may assume about it.
// The static_assert below turns "added an ActionType and forgot a row" into a compile error;
// a wrong row makes one of the three tests fail. This is the guard against the v0.1.1 P0:
// KeyboardPress was added and ActionScale never learned about it.
namespace {

struct Contract {
    ActionType type;
    bool hasHold; // holdMs is meaningful and takes part in speed scaling
    bool hasCoords; // screen adaptation scales x and y
};

constexpr Contract kContracts[] = {
        {.type = ActionType::MouseMove, .hasHold = false, .hasCoords = true},
        {.type = ActionType::MouseClick, .hasHold = true, .hasCoords = true},
        {.type = ActionType::MouseWheel, .hasHold = false, .hasCoords = false},
        {.type = ActionType::Keyboard, .hasHold = false, .hasCoords = false},
        {.type = ActionType::KeyboardPress, .hasHold = true, .hasCoords = false},
        {.type = ActionType::MouseDown, .hasHold = false, .hasCoords = true},
        {.type = ActionType::MouseUp, .hasHold = false, .hasCoords = true},
        {.type = ActionType::Delay, .hasHold = false, .hasCoords = false},
};

static_assert(std::size(kContracts) == std::size(kActionTypeEntries),
              "fill in a kContracts row for every ActionType (tests/test_action_contract.cpp)");

// A value that is legal for every type at once, so one loop can cover all of them.
[[nodiscard]] Action makeSample(const Contract &c) {
    Action a;
    a.type = c.type;
    a.x = 100;
    a.y = 200;
    a.holdMs = c.hasHold ? 100 : 0;
    a.delayMs = 100;
    a.wheelDirection = WheelDirection::Up;
    a.wheelSteps = 1;
    a.button = MouseButton::Left;
    a.hotkey = Hotkey{.modifiers = 0u, .vk = 0x41};
    a.keyEvent = KeyEventType::Down;
    return a;
}

TEST(ActionContract, HoldScalesExactlyWhenDeclared) {
    for (const auto &c : kContracts) {
        std::vector<Action> actions{makeSample(c)};

        action::scaleActions(actions, 2.0);

        EXPECT_EQ(actions[0].delayMs, 50) << actionTypeToString(c.type) << ": delay always scales";
        if (c.hasHold) {
            EXPECT_EQ(actions[0].holdMs, 50) << actionTypeToString(c.type) << ": hold must scale";
        } else {
            EXPECT_EQ(actions[0].holdMs, 0) << actionTypeToString(c.type) << ": hold must stay 0";
        }
    }
}

TEST(ActionContract, CoordinatesScaleExactlyWhenDeclared) {
    const ScreenSpec from{.width = 1000, .height = 1000, .dpi = 96};
    const ScreenSpec to{.width = 2000, .height = 2000, .dpi = 96};

    for (const auto &c : kContracts) {
        std::vector<Action> actions{makeSample(c)};

        coord::adaptActions(actions, from, to);

        const int expectedX = c.hasCoords ? 200 : 100;
        const int expectedY = c.hasCoords ? 400 : 200;
        EXPECT_EQ(actions[0].x, expectedX) << actionTypeToString(c.type);
        EXPECT_EQ(actions[0].y, expectedY) << actionTypeToString(c.type);
    }
}

TEST(ActionContract, EveryTypeSurvivesJsonRoundTrip) {
    for (const auto &c : kContracts) {
        const auto original = makeSample(c);

        const auto parsed = nlohmann::json(original).get<Action>();

        EXPECT_EQ(parsed.type, original.type) << actionTypeToString(c.type);
        EXPECT_EQ(parsed.delayMs, original.delayMs) << actionTypeToString(c.type);
        if (c.hasHold) {
            EXPECT_EQ(parsed.holdMs, original.holdMs) << actionTypeToString(c.type);
        }
        if (c.hasCoords) {
            EXPECT_EQ(parsed.x, original.x) << actionTypeToString(c.type);
            EXPECT_EQ(parsed.y, original.y) << actionTypeToString(c.type);
        }
    }
}

} // namespace
