#include "fsm/RoutineDef.hpp"

#include <algorithm>

#include <nlohmann/json.hpp>

#include "core/ConfigLoader.hpp"
#include "core/Logger.hpp"

namespace tgbot{

namespace {

cv::Rect parseRoi(const nlohmann::json& j, const char* key = "roi") {
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 4) {
        return {};
    }
    const auto& r = j[key];
    return cv::Rect(r[0].get<int>(), r[1].get<int>(), r[2].get<int>(), r[3].get<int>());
}

cv::Point parsePoint(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 2) {
        return {};
    }
    const auto& p = j[key];
    return cv::Point(p[0].get<int>(), p[1].get<int>());
}

ActionType parseActionType(const std::string& typeStr) {
    if (typeStr == "tap")       return ActionType::TapDetected;
    if (typeStr == "tap_point") return ActionType::TapPoint;
    if (typeStr == "swipe")     return ActionType::Swipe;
    if (typeStr == "wait")       return ActionType::Wait;
    if (typeStr == "wait_until") return ActionType::WaitUntil;
    if (typeStr == "key_back")   return ActionType::KeyBack;
    if (typeStr == "finish")    return ActionType::Finish;

    Logger::instance().warn("Tipo de acao desconhecido '" + typeStr + "', usando 'tap'.");
    return ActionType::TapDetected;
}

ActionDef parseAction(const nlohmann::json& j) {
    ActionDef act;
    act.ifTemplate = j.value("if_template", "");
    act.threshold = j.value("threshold", -1.0);
    act.roi = parseRoi(j);
    act.unlessTemplate = j.value("unless_template", "");
    act.unlessThreshold = j.value("unless_threshold", -1.0);
    act.unlessRoi = parseRoi(j, "unless_roi");
    act.badgeTemplate = j.value("badge_template", "");
    act.badgeThreshold = j.value("badge_threshold", -1.0);
    act.badgeOffsetRoi = parseRoi(j, "badge_offset_roi");
    act.ifFlag = j.value("if_flag", "");
    act.unlessFlag = j.value("unless_flag", "");
    act.setFlag = j.value("set_flag", "");
    act.ifPrevState = j.value("if_prev_state", "");
    act.type = parseActionType(j.value("action", "tap"));
    act.targetTemplate = j.value("target_template", "");
    act.targetThreshold = j.value("target_threshold", -1.0);
    act.targetRoi = parseRoi(j, "target_roi");
    act.tapPoint = parsePoint(j, "point");
    act.tapOffset = parsePoint(j, "tap_offset");
    act.swipeFrom = parsePoint(j, "from");
    act.swipeTo = parsePoint(j, "to");
    act.swipeDurationMs = j.value("duration_ms", 350);

    if (j.contains("wait_ms") && j["wait_ms"].is_array() && j["wait_ms"].size() == 2) {
        act.waitMinMs = j["wait_ms"][0].get<int>();
        act.waitMaxMs = j["wait_ms"][1].get<int>();
    }

    act.maxRuns = j.value("max_runs", 0);
    if (j.value("once", false)) {
        act.maxRuns = 1;
    }
    act.perVisit = j.value("per_visit", false);
    act.waitStable = j.value("wait_stable", false);
    act.waitStableRoi = parseRoi(j, "wait_stable_roi");
    act.untilTemplate = j.value("until_template", "");
    act.untilThreshold = j.value("until_threshold", -1.0);
    act.untilRoi = parseRoi(j, "until_roi");
    act.timeoutMs = j.value("timeout_ms", 3000);
    act.pollMs = j.value("poll_ms", 200);
    act.dimRoi = parseRoi(j, "dim_roi");
    act.dimMaxLuma = j.value("dim_max_luma", 45.0);
    act.ocrRoi = parseRoi(j, "ocr_roi");
    act.ocrContains = j.value("ocr_contains", "");
    act.ocrWhitelist = j.value("ocr_whitelist", "");
    act.ocrMinNumber = j.value("ocr_min_number", -1);
    act.ocrMaxNumber = j.value("ocr_max_number", -1);
    act.ocrMinConf = j.value("ocr_min_conf", -1.0);
    act.verifyEffect = j.value("verify_effect", false);
    act.verifyRoi = parseRoi(j, "verify_roi");
    act.verifyMinDiff = j.value("verify_min_diff", 2.0);
    act.verifyDelayMs = std::max(0, j.value("verify_delay_ms", 400));
    act.verifyRetries = std::max(0, j.value("verify_retries", 2));
    return act;
}

StateDef parseState(const nlohmann::json& j) {
    StateDef st;
    st.id = j.at("id").get<std::string>();
    st.detectTemplate = j.at("detect_template").get<std::string>();
    st.threshold = j.value("threshold", -1.0);
    st.roi = parseRoi(j);
    st.haltOnDimmedNav = j.value("halt_on_dimmed_nav", false);
    st.isRoot = j.value("is_root", false);
    if (j.contains("expected_next") && j["expected_next"].is_array()) {
        for (const auto& item : j["expected_next"]) {
            if (item.is_string()) {
                st.expectedNext.push_back(item.get<std::string>());
            }
        }
    }

    if (j.contains("actions") && j["actions"].is_array()) {
        for (const auto& actJson : j["actions"]) {
            st.actions.push_back(parseAction(actJson));
        }
    }
    return st;
}

}

std::optional<RoutineDef> loadRoutineFromFile(const std::filesystem::path& path) {
    const auto jsonOpt = ConfigLoader::loadJsonFile(path);
    if (!jsonOpt.has_value()) {
        return std::nullopt;
    }

    const auto& j = *jsonOpt;
    try {
        RoutineDef routine;
        routine.name = j.at("routine_name").get<std::string>();
        routine.defaultThreshold = j.value("default_threshold", 0.85);
        routine.ocrMinConf = j.value("ocr_min_conf", 0.75);
        routine.loopIntervalMs = j.value("loop_interval_ms", 600);
        routine.stuckTimeoutSec = j.value("stuck_timeout_sec", 45);
        routine.anomalyNavDimRoi = parseRoi(j, "anomaly_nav_dim_roi");
        routine.anomalyNavDimMaxLuma = j.value("anomaly_nav_dim_max_luma", 45.0);
        routine.anomalyUnknownTimeoutSec = j.value("anomaly_unknown_timeout_sec", 0);

        if (j.contains("global_handlers") && j["global_handlers"].is_array()) {
            for (const auto& hJson : j["global_handlers"]) {
                routine.globalHandlers.push_back(parseState(hJson));
            }
        }

        for (const auto& sJson : j.at("states")) {
            routine.states.push_back(parseState(sJson));
        }

        return routine;
    } catch (const nlohmann::json::exception& e) {
        Logger::instance().error("Erro na estrutura da rotina (" + path.string() + "): " + e.what());
        return std::nullopt;
    }
}

}