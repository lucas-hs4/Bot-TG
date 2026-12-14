#include "fsm/RoutineDef.hpp"

#include <algorithm>
#include <cctype>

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

std::vector<std::string> parseNonEmptyStringList(const nlohmann::json& j, const char* key) {
    std::vector<std::string> out;
    if (!j.contains(key)) {
        return out;
    }
    if (!j[key].is_array()) {
        Logger::instance().warn("Campo '" + std::string(key) + "' deve ser um array de strings (ignorado).");
        return out;
    }
    for (const auto& item : j[key]) {
        if (!item.is_string()) {
            Logger::instance().warn("Elemento nao-string em '" + std::string(key) + "' (ignorado).");
            continue;
        }
        const std::string val = item.get<std::string>();
        if (val.empty()) {
            Logger::instance().warn("String vazia em '" + std::string(key) + "' (ignorada).");
            continue;
        }
        out.push_back(val);
    }
    return out;
}

std::optional<int> parseDayToken(const std::string& raw) {
    std::string s;
    s.reserve(raw.size());
    for (char ch : raw) {
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (s == "sun") return 0;
    if (s == "mon") return 1;
    if (s == "tue") return 2;
    if (s == "wed") return 3;
    if (s == "thu") return 4;
    if (s == "fri") return 5;
    if (s == "sat") return 6;
    return std::nullopt;
}

std::vector<int> parseIfDays(const nlohmann::json& j) {
    std::vector<int> days;
    if (!j.contains("if_days") || !j["if_days"].is_array()) {
        return days;
    }
    for (const auto& item : j["if_days"]) {
        if (!item.is_string()) {
            Logger::instance().warn("Token invalido em 'if_days' (nao-string), ignorado.");
            continue;
        }
        const std::string token = item.get<std::string>();
        const auto dayOpt = parseDayToken(token);
        if (!dayOpt.has_value()) {
            Logger::instance().warn("Dia invalido em 'if_days': '" + token + "' (ignorado).");
            continue;
        }
        days.push_back(*dayOpt);
    }
    return days;
}

std::optional<int> parseHHMM(const std::string& s) {
    if (s.size() != 5 || s[2] != ':') {
        return std::nullopt;
    }
    for (std::size_t i : {std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{4}}) {
        if (std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
            return std::nullopt;
        }
    }
    const int hh = (s[0] - '0') * 10 + (s[1] - '0');
    const int mm = (s[3] - '0') * 10 + (s[4] - '0');
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        return std::nullopt;
    }
    return hh * 60 + mm;
}

std::vector<TimeWindow> parseIfTimeBetween(const nlohmann::json& j) {
    std::vector<TimeWindow> windows;
    if (!j.contains("if_time_between") || !j["if_time_between"].is_array() || j["if_time_between"].empty()) {
        return windows;
    }
    const auto& arr = j["if_time_between"];
    auto tryAddPair = [&](const nlohmann::json& pair) {
        if (!pair.is_array() || pair.size() != 2 || !pair[0].is_string() || !pair[1].is_string()) {
            Logger::instance().warn("Janela invalida em 'if_time_between' (esperado [\"HH:MM\", \"HH:MM\"]), ignorada.");
            return;
        }
        const auto sOpt = parseHHMM(pair[0].get<std::string>());
        const auto eOpt = parseHHMM(pair[1].get<std::string>());
        if (!sOpt.has_value() || !eOpt.has_value()) {
            Logger::instance().warn("Horario invalido em 'if_time_between': ['" +
                                    pair[0].get<std::string>() + "', '" + pair[1].get<std::string>() + "'] (ignorado).");
            return;
        }
        windows.push_back(TimeWindow{*sOpt, *eOpt});
    };

    if (arr[0].is_string()) {
        tryAddPair(arr);
    } else {
        for (const auto& item : arr) {
            tryAddPair(item);
        }
    }
    return windows;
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
    act.edgeMatch = j.value("edge_match", false);
    act.unlessTemplate = j.value("unless_template", "");
    act.unlessThreshold = j.value("unless_threshold", -1.0);
    act.unlessRoi = parseRoi(j, "unless_roi");
    act.badgeTemplate = j.value("badge_template", "");
    act.badgeThreshold = j.value("badge_threshold", -1.0);
    act.badgeOffsetRoi = parseRoi(j, "badge_offset_roi");
    act.ifFlag = j.value("if_flag", "");
    act.unlessFlag = j.value("unless_flag", "");
    act.setFlag = j.value("set_flag", "");
    act.clearFlags = parseNonEmptyStringList(j, "clear_flags");
    act.resetActionCountsForStates = parseNonEmptyStringList(j, "reset_action_counts_for_states");
    act.ifPrevState = j.value("if_prev_state", "");
    act.type = parseActionType(j.value("action", "tap"));
    act.label = j.value("label", "");
    act.targetTemplate = j.value("target_template", "");
    act.targetThreshold = j.value("target_threshold", -1.0);
    act.targetRoi = parseRoi(j, "target_roi");
    act.targetEdgeMatch = j.value("target_edge_match", false);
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
    act.satRoi = parseRoi(j, "sat_roi");
    act.minSat = j.value("min_sat", -1.0);
    act.maxSat = j.value("max_sat", -1.0);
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
    act.ignoreStagnation = j.value("ignore_stagnation", false);
    act.financialGuard = j.value("financial_guard", false);
    act.bypassFinancialGuard = j.value("bypass_financial_guard", false);
    act.ifDays = parseIfDays(j);
    act.ifTimeBetween = parseIfTimeBetween(j);
    act.expectedNextStates = parseNonEmptyStringList(j, "expected_next_states");
    if (j.contains("expect_work") && j["expect_work"].is_boolean()) {
        act.expectWork = j["expect_work"].get<bool>();
    }
    act.isExit = j.value("is_exit", false);
    return act;
}

StateDef parseState(const nlohmann::json& j) {
    StateDef st;
    st.id = j.at("id").get<std::string>();
    st.displayName = j.value("display_name", "");
    st.silentTelemetry = j.value("silent_telemetry", false);
    st.detectTemplate = j.at("detect_template").get<std::string>();
    st.threshold = j.value("threshold", -1.0);
    st.roi = parseRoi(j);
    st.edgeMatch = j.value("edge_match", false);
    st.haltOnDimmedNav = j.value("halt_on_dimmed_nav", false);
    st.isRoot = j.value("is_root", false);
    st.financialGuard = j.value("financial_guard", false);
    if (j.contains("expected_next") && j["expected_next"].is_array()) {
        for (const auto& item : j["expected_next"]) {
            if (item.is_string()) {
                st.expectedNext.push_back(item.get<std::string>());
            }
        }
    }
    st.ifDays = parseIfDays(j);
    st.ifTimeBetween = parseIfTimeBetween(j);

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
        routine.resetHour = std::clamp(j.value("reset_hour", 10), 0, 23);
        routine.stagnationMaxRepeats = j.value("stagnation_max_repeats", 4);
        routine.stagnationMinDiff = j.value("stagnation_min_diff", 1.5);
        routine.stagnationMaxVerifyFailures = j.value("stagnation_max_verify_failures", 2);
        if (j.contains("financial_guard_templates") && j["financial_guard_templates"].is_array()) {
            for (const auto& item : j["financial_guard_templates"]) {
                if (item.is_string()) {
                    routine.financialGuardTemplates.push_back(item.get<std::string>());
                }
            }
        }
        routine.financialGuardThreshold = j.value("financial_guard_threshold", 0.85);
        routine.financialGuardMarginPx = std::max(0, j.value("financial_guard_margin_px", 40));
        if (j.contains("financial_guard_ocr_keywords") && j["financial_guard_ocr_keywords"].is_array()) {
            for (const auto& item : j["financial_guard_ocr_keywords"]) {
                if (item.is_string()) {
                    routine.financialGuardOcrKeywords.push_back(item.get<std::string>());
                }
            }
        }
        routine.financialGuardOcrMinConf = j.value("financial_guard_ocr_min_conf", 0.65);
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