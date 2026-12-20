#include "common/ClickerParams.hpp"

#include <algorithm>

namespace {
    // Import bounds match the spin ranges in ClickerPanel; imported files are hand-editable.
    inline constexpr int kParamCoordMax = 32767;
    inline constexpr int kWheelStepsMin = 1;
    inline constexpr int kWheelStepsMax = 10;
    inline constexpr int kIntervalMsMin = 10;
    inline constexpr int kIntervalMsMax = 60000;
    inline constexpr int kHoldMsMin = 5;
    inline constexpr int kHoldMsMax = 200;
} // namespace

void to_json(nlohmann::json &j, const ClickerParams &p) {
    j = nlohmann::json::object();
    j["ignorePosition"] = p.ignorePosition;
    j["x"] = p.x;
    j["y"] = p.y;
    j["clickType"] = clickTypeToString(p.clickType);
    j["wheelSteps"] = p.wheelSteps;
    j["intervalMs"] = p.intervalMs;
    j["holdMs"] = p.holdMs;
    j["run"] = p.run;
}

void from_json(const nlohmann::json &j, ClickerParams &p) {
    p = ClickerParams{};
    p.ignorePosition = j.value("ignorePosition", false);
    p.x = std::clamp(j.value("x", 0), -kParamCoordMax, kParamCoordMax);
    p.y = std::clamp(j.value("y", 0), -kParamCoordMax, kParamCoordMax);
    p.clickType = clickTypeFromString(j.value("clickType", std::string{"Left"}));
    p.wheelSteps = std::clamp(j.value("wheelSteps", 1), kWheelStepsMin, kWheelStepsMax);
    p.intervalMs = std::clamp(j.value("intervalMs", 100), kIntervalMsMin, kIntervalMsMax);
    p.holdMs = std::clamp(j.value("holdMs", 50), kHoldMsMin, kHoldMsMax);
    if (j.contains("run") && j["run"].is_object()) {
        p.run = j["run"].get<RunSpec>();
    }
}
