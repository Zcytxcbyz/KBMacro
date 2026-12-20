#include "common/KeyboardParams.hpp"
#include "common/Hotkey.hpp"

#include <algorithm>

namespace {
    inline constexpr int kIntervalMsMin = 10;
    inline constexpr int kIntervalMsMax = 60000;
    inline constexpr int kHoldMsMin = 5;
    inline constexpr int kHoldMsMax = 200;
} // namespace

void to_json(nlohmann::json &j, const KeyboardParams &p) {
    j = nlohmann::json::object();
    j["hotkey"] = p.hotkey;
    j["intervalMs"] = p.intervalMs;
    j["holdMs"] = p.holdMs;
    j["run"] = p.run;
}

void from_json(const nlohmann::json &j, KeyboardParams &p) {
    p = KeyboardParams{};
    if (j.contains("hotkey") && j["hotkey"].is_object()) {
        p.hotkey = j["hotkey"].get<Hotkey>();
    }
    p.intervalMs = std::clamp(j.value("intervalMs", 100), kIntervalMsMin, kIntervalMsMax);
    p.holdMs = std::clamp(j.value("holdMs", 50), kHoldMsMin, kHoldMsMax);
    if (j.contains("run") && j["run"].is_object()) {
        p.run = j["run"].get<RunSpec>();
    }
}
