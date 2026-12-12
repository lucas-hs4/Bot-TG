#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"

namespace tgbot {

struct DetectedBuffSlot {
    int slotIndex = -1;
    std::string matchedBuffId;
    double matchConfidence = 0.0;
    std::string iconHash;
};

struct CharacterDetailsSnapshot {
    bool modalOpen = false;
    double modalConfidence = 0.0;
    int weakCurrent = 0;
    int weakMax = 0;
    std::optional<int> atkTotal;
    std::optional<int> defTotal;
    std::optional<int> hpCurrent;
    std::optional<int> hpMax;
    std::string rawAtkText;
    std::string rawDefText;
    std::string rawHpText;
    int occupiedBuffSlots = 0;
    std::vector<int> occupiedBuffIndices;
    std::vector<DetectedBuffSlot> detectedBuffs;
    bool tooltipOpen = false;
    std::string tooltipTitle;
    std::string tooltipBody;
};

struct BattlePerceptionOptions {
    std::vector<int> allowedAllyIds;
    std::string modeId;
    std::string supremeSkillId;
};

struct BattleLayout {
    static constexpr std::array<int, 7> kCardX = {293, 387, 482, 576, 670, 765, 859};
    static constexpr int kCardY = 532;
    static constexpr int kCardW = 92;
    static constexpr int kCardH = 140;

    static inline const cv::Rect kCardPortraitRel{14, 12, 56, 58};
    static inline const cv::Rect kCardStarsRel{36, 104, 48, 30};
    static inline const cv::Rect kCardBorderTopRel{12, 0, 55, 8};
    static inline const cv::Rect kCardBorderBotRel{4, 132, 72, 8};
    static inline const cv::Rect kCardWeakRel{4, 84, 84, 28};

    static constexpr std::array<int, 4> kVazioX = {527, 589, 651, 713};
    static constexpr int kVazioY = 476;
    static constexpr int kVazioW = 40;
    static constexpr int kVazioH = 17;

    static inline const cv::Rect kFieldRoi{60, 140, 1060, 325};
    static constexpr double kHpBarFullWidth = 87.0;
    static constexpr int kTrunkOffsetY = 65;

    static inline const cv::Rect kSupremeTextRoi{206, 654, 52, 22};
    static inline const cv::Rect kSupremeOrbRoi{174, 545, 116, 114};
    static inline const cv::Rect kWaveRoi{1120, 634, 115, 38};
    static inline const cv::Rect kPauseRoi{10, 72, 74, 40};
    static inline const cv::Rect kAutoRoi{172, 72, 78, 40};

    static inline const cv::Rect kModalTitleRoi{285, 180, 420, 44};
    static inline const cv::Rect kModalCloseBtnRoi{958, 184, 38, 34};
    static constexpr std::array<int, 4> kModalWeakX = {315, 334, 353, 372};
    static constexpr int kModalWeakY = 326;
    static constexpr int kModalWeakW = 17;
    static constexpr int kModalWeakH = 17;

    static inline const cv::Rect kModalAtkRoi{345, 349, 210, 24};
    static inline const cv::Rect kModalDefRoi{345, 381, 210, 24};
    static inline const cv::Rect kModalHpRoi{345, 413, 210, 24};

    static constexpr int kModalBuffX0 = 315;
    static constexpr int kModalBuffY0 = 453;
    static constexpr int kModalBuffW = 26;
    static constexpr int kModalBuffH = 26;
    static constexpr int kModalBuffStepX = 30;
    static constexpr int kModalBuffCount = 8;

    static inline const cv::Rect kTooltipBoxRoi{312, 486, 254, 126};
    static inline const cv::Rect kTooltipTitleRoi{322, 494, 234, 28};
    static inline const cv::Rect kTooltipBodyRoi{322, 526, 234, 80};

    static cv::Rect cardSlotRect(int idx) noexcept {
        return {kCardX[static_cast<std::size_t>(idx)], kCardY, kCardW, kCardH};
    }

    static cv::Rect vazioSlotRect(int idx) noexcept {
        return {kVazioX[static_cast<std::size_t>(idx)], kVazioY, kVazioW, kVazioH};
    }

    static cv::Rect modalWeakRect(int idx) noexcept {
        return {kModalWeakX[static_cast<std::size_t>(idx)], kModalWeakY, kModalWeakW, kModalWeakH};
    }

    static cv::Rect modalBuffRect(int idx) noexcept {
        return {kModalBuffX0 + idx * kModalBuffStepX, kModalBuffY0, kModalBuffW, kModalBuffH};
    }
};

class BattlePerception {
public:
    BattleState analyzeBattleFrame(const cv::Mat& frame,
                                   const ScreenDetector& detector,
                                   IOcrEngine* ocr,
                                   const KnowledgeBase* kb,
                                   const BattlePerceptionOptions& opts = {}) const;

    CharacterDetailsSnapshot analyzeCharacterDetailsModal(const cv::Mat& frame,
                                                          const ScreenDetector& detector,
                                                          IOcrEngine* ocr) const;

    cv::Point computeTrunkLongPressPoint(const UnitState& unit) const noexcept;

    bool catalogUnknownBuff(const cv::Mat& frame,
                            int buffSlotIndex,
                            const DetectedBuffSlot& buff,
                            const std::string& tooltipTitle,
                            const std::string& tooltipBody,
                            const std::filesystem::path& outputRoot = "debug/unknown_buffs") const;

    cv::Mat renderBattleDebugOverlay(const cv::Mat& frame,
                                     const BattleState& state,
                                     const CharacterDetailsSnapshot& modal) const;
};

}
