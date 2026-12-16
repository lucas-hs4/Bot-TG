#pragma once

#include <optional>
#include <string>
#include <vector>

#include <opencv2/core/mat.hpp>

#include "tactical/KnowledgeBase.hpp"

namespace tgbot {

class IOcrEngine;
class ScreenDetector;

struct ArenaOpponentInfo {
    int slot = 0;
    int pc = 0;
};

struct ScreenReadResult {
    bool ok = true;
    std::string screenType = "unknown";
    std::string suggestedMode;
    std::string detectedFaction;
    std::string specialRulesText;
    bool isArenaFormation = false;
    bool assistantsLocked = false;

    std::optional<int> ourPc;
    std::optional<int> enemyTotalPc;

    // stage_enemy_details
    int enemyCount = 0;
    std::string selectedEnemyAttribute;
    std::optional<int> selectedEnemyAtk;
    std::optional<int> selectedEnemyDef;
    std::optional<int> selectedEnemyHp;

    // arena_enemy_details
    std::vector<std::string> enemyAttributes;

    // arena_select_opponent
    std::vector<ArenaOpponentInfo> opponents;

    // battle_active
    int waveCurrent = 0;
    int waveTotal = 0;
    int enemiesAlive = 0;
    std::string handSummary;

    std::string message;
};

class ScreenReader {
public:
    ScreenReadResult readScreen(const cv::Mat& frame,
                                IOcrEngine* ocr,
                                ScreenDetector* detector = nullptr,
                                const KnowledgeBase* kb = nullptr) const;

    static std::optional<int> parseCompactNumber(const std::string& raw);
    static std::string classifyAttributeDiamondHsv(const cv::Mat& frame, const cv::Rect& roi);
};

} // namespace tgbot
