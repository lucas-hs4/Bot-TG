#include "vision/BattlePerception.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <sstream>

#include <opencv2/imgproc.hpp>

#include "vision/ImageUtils.hpp"

namespace tgbot {

namespace {

constexpr double kCardMatchThreshold = 0.72;
constexpr double kVazioBlueThreshold = 0.22;
constexpr double kGoldBorderThreshold = 0.15;
constexpr double kWeakBadgeThreshold = 0.12;
constexpr double kModalTitleThreshold = 0.85;
constexpr double kModalWeakFilledThreshold = 0.15;
constexpr double kModalBuffStdDevThreshold = 22.0;

constexpr img::HsvRange kVazioBlueHsv{92, 118, 120, 255, 110, 255};
constexpr img::HsvRange kStarYellowHsv{18, 36, 150, 255, 180, 255};
constexpr img::HsvRange kStarYellowDimHsv{18, 36, 120, 255, 85, 255};
constexpr img::HsvRange kGoldBorderHsv{14, 34, 130, 255, 160, 255};
constexpr img::HsvRange kGoldBorderDimHsv{14, 34, 100, 255, 75, 255};
constexpr img::HsvRange kWeakRedHsv{170, 8, 160, 255, 140, 255};
constexpr img::HsvRange kModalWeakRedHsv{170, 10, 140, 255, 100, 255};
constexpr img::HsvRange kSupremeWhiteHsv{0, 180, 0, 75, 140, 255};
constexpr img::HsvRange kSupremeWhiteDimHsv{0, 180, 0, 75, 70, 255};
constexpr img::HsvRange kWaveWhiteHsv{0, 180, 0, 80, 120, 255};
constexpr img::HsvRange kWaveWhiteDimHsv{0, 180, 0, 80, 65, 255};

std::optional<int> parseLeadingInt(const std::string& text) {
    std::string digits;
    for (char ch : text) {
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            digits.push_back(ch);
        } else if (!digits.empty()) {
            break;
        }
    }
    if (digits.empty()) {
        return std::nullopt;
    }
    try {
        return std::stoi(digits);
    } catch (...) {
        return std::nullopt;
    }
}

void parseWavePair(const std::string& text, int& waveCur, int& waveTot) {
    const std::size_t slash = text.find('/');
    if (slash == std::string::npos) {
        return;
    }
    std::string leftDigits;
    for (std::size_t i = slash; i > 0; --i) {
        const char ch = text[i - 1];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            leftDigits.push_back(ch);
        } else if (!leftDigits.empty()) {
            break;
        }
    }
    std::reverse(leftDigits.begin(), leftDigits.end());
    const auto right = parseLeadingInt(text.substr(slash + 1));
    if (!leftDigits.empty() && right.has_value()) {
        try {
            const int a = std::stoi(leftDigits);
            const int b = *right;
            if (a > 0 && b >= a) {
                waveCur = a;
                waveTot = b;
            }
        } catch (...) {
        }
    }
}

void parseHpPair(const std::string& text,
                 std::optional<int>& hpCur,
                 std::optional<int>& hpMax) {
    const std::size_t slash = text.find('/');
    if (slash == std::string::npos) {
        hpCur = parseLeadingInt(text);
        return;
    }
    hpCur = parseLeadingInt(text.substr(0, slash));
    const std::string rightPart = text.substr(slash + 1);
    const std::size_t paren = rightPart.find('(');
    hpMax = parseLeadingInt(paren == std::string::npos ? rightPart : rightPart.substr(0, paren));
}

cv::Mat preprocessModalStatOcr(const cv::Mat& frame, const cv::Rect& roi) {
    const cv::Rect safeRoi = img::clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return {};
    }
    cv::Mat resized;
    cv::resize(frame(safeRoi), resized, cv::Size(), 3.0, 3.0, cv::INTER_CUBIC);

    const std::vector<img::HsvRange> textRanges = {
        {0, 180, 0, 75, 145, 255},
        {170, 10, 90, 255, 110, 255}
    };
    const cv::Mat mask = img::createHsvMaskMulti(resized, textRanges);
    if (mask.empty()) {
        return {};
    }
    cv::Mat inverted;
    cv::bitwise_not(mask, inverted);
    cv::Mat padded;
    cv::copyMakeBorder(inverted, padded, 12, 12, 12, 12, cv::BORDER_CONSTANT, cv::Scalar(255));
    return padded;
}

std::optional<int> parseCardIdFromTemplateKey(const std::string& key) {
    const std::filesystem::path p(key);
    const std::string stem = p.stem().string();
    if (stem.empty()) {
        return std::nullopt;
    }
    for (char ch : stem) {
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            return std::nullopt;
        }
    }
    try {
        return std::stoi(stem);
    } catch (...) {
        return std::nullopt;
    }
}

}

BattleState BattlePerception::analyzeBattleFrame(const cv::Mat& frame,
                                                 const ScreenDetector& detector,
                                                 IOcrEngine* ocr,
                                                 const KnowledgeBase* kb,
                                                 const BattlePerceptionOptions& opts) const {
    BattleState state;
    state.modeId = opts.modeId;
    state.supremeSkillId = opts.supremeSkillId;
    state.maxActionSlots = 4;

    if (frame.empty() || frame.type() != CV_8UC3) {
        return state;
    }

    // Verifica se o modal Detalhes do Personagem está aberto (escurece o fundo)
    const bool modalDimmed = detector.hasTemplate("battle/detalhes_personagem_title.png") &&
                             detector.findTemplate(frame, "battle/detalhes_personagem_title.png",
                                                   kModalTitleThreshold, BattleLayout::kModalTitleRoi).found;

    // 1. Fila de ação VAZIO (slots 0..3)
    int freeSlots = 0;
    for (int i = 0; i < 4; ++i) {
        const double ratio = img::computeMaskRatio(frame, BattleLayout::vazioSlotRect(i), kVazioBlueHsv);
        if (ratio >= kVazioBlueThreshold) {
            ++freeSlots;
        }
    }
    state.usedActionSlots = std::clamp(4 - freeSlots, 0, 4);

    // 2. Lista de templates candidatos de cartas
    struct CardCandidate {
        std::string key;
        int charId = 0;
        bool isEnergy = false;
    };
    std::vector<CardCandidate> candidates;
    if (detector.hasTemplate("battle/cards/energy_card.png")) {
        candidates.push_back({"battle/cards/energy_card.png", 0, true});
    }
    if (!opts.allowedAllyIds.empty()) {
        for (int id : opts.allowedAllyIds) {
            const std::string key = "battle/cards/" + std::to_string(id) + ".png";
            if (detector.hasTemplate(key)) {
                candidates.push_back({key, id, false});
            }
        }
    } else {
        for (const std::string& key : detector.listTemplatesWithPrefix("battle/cards/")) {
            if (key == "battle/cards/energy_card.png") {
                continue;
            }
            const auto idOpt = parseCardIdFromTemplateKey(key);
            if (idOpt.has_value()) {
                candidates.push_back({key, *idOpt, false});
            }
        }
    }

    // 3. 7 Cartas na mão (slots 0..6)
    const img::HsvRange starHsv = modalDimmed ? kStarYellowDimHsv : kStarYellowHsv;
    const img::HsvRange goldHsv = modalDimmed ? kGoldBorderDimHsv : kGoldBorderHsv;

    int matchedCards = 0;
    for (int i = 0; i < 7; ++i) {
        HandCard& card = state.hand[static_cast<std::size_t>(i)];
        card.slotIndex = i;
        const cv::Rect slotRect = BattleLayout::cardSlotRect(i);

        // Sub-ROI do retrato com margem ±4px
        const cv::Rect searchRoi(
            slotRect.x + BattleLayout::kCardPortraitRel.x - 4,
            slotRect.y + BattleLayout::kCardPortraitRel.y - 4,
            BattleLayout::kCardPortraitRel.width + 8,
            BattleLayout::kCardPortraitRel.height + 8);

        double bestConf = -1.0;
        const CardCandidate* bestCand = nullptr;
        for (const auto& cand : candidates) {
            const MatchResult res = detector.findTemplate(frame, cand.key, 0.0, searchRoi, false);
            if (res.confidence > bestConf) {
                bestConf = res.confidence;
                bestCand = &cand;
            }
        }

        if (bestCand != nullptr && bestConf >= kCardMatchThreshold) {
            card.occupied = true;
            card.matchConfidence = bestConf;
            card.isEnergyCard = bestCand->isEnergy;
            card.ownerCharacterId = bestCand->charId;
            if (!card.isEnergyCard && !opts.allowedAllyIds.empty()) {
                const auto it = std::find(opts.allowedAllyIds.begin(), opts.allowedAllyIds.end(), card.ownerCharacterId);
                if (it != opts.allowedAllyIds.end()) {
                    const int idx = static_cast<int>(std::distance(opts.allowedAllyIds.begin(), it));
                    if (idx < 4) {
                        card.ownerUnitSlot = idx;
                    }
                }
            }
            ++matchedCards;
        } else {
            card.occupied = false;
            card.matchConfidence = std::max(0.0, bestConf);
        }

        // Estrelas (1*/2*/3*) + validação cruzada com moldura dourada
        const cv::Rect starsRoi(
            slotRect.x + BattleLayout::kCardStarsRel.x,
            slotRect.y + BattleLayout::kCardStarsRel.y,
            BattleLayout::kCardStarsRel.width,
            BattleLayout::kCardStarsRel.height);
        const auto blobs = img::findColorBlobs(frame, starsRoi, starHsv, 8, 8, 40.0);

        const cv::Rect borderTop(
            slotRect.x + BattleLayout::kCardBorderTopRel.x,
            slotRect.y + BattleLayout::kCardBorderTopRel.y,
            BattleLayout::kCardBorderTopRel.width,
            BattleLayout::kCardBorderTopRel.height);
        const cv::Rect borderBot(
            slotRect.x + BattleLayout::kCardBorderBotRel.x,
            slotRect.y + BattleLayout::kCardBorderBotRel.y,
            BattleLayout::kCardBorderBotRel.width,
            BattleLayout::kCardBorderBotRel.height);
        const double goldRatio = std::max(
            img::computeMaskRatio(frame, borderTop, goldHsv),
            img::computeMaskRatio(frame, borderBot, goldHsv));
        const bool hasGoldBorder = goldRatio >= kGoldBorderThreshold;

        if (blobs.size() >= 3) {
            card.starRank = 3;
        } else if (blobs.size() == 2) {
            card.starRank = 2;
        } else if (blobs.size() == 1) {
            if (blobs[0].width >= 26 || hasGoldBorder) {
                card.starRank = 2;
            } else {
                card.starRank = 1;
            }
        } else {
            card.starRank = hasGoldBorder ? 2 : 0;
        }

        // Selo WEAK!!
        const cv::Rect weakRoi(
            slotRect.x + BattleLayout::kCardWeakRel.x,
            slotRect.y + BattleLayout::kCardWeakRel.y,
            BattleLayout::kCardWeakRel.width,
            BattleLayout::kCardWeakRel.height);
        const double weakRatio = img::computeMaskRatio(frame, weakRoi, kWeakRedHsv);
        card.hasUniversalWeak = (weakRatio >= kWeakBadgeThreshold);
    }

    // 4. Fase da batalha
    if (freeSlots > 0 || matchedCards >= 4) {
        state.phase = BattlePhase::Planning;
    } else {
        state.phase = BattlePhase::Animating;
    }

    // 5. Preencher metadados básicos de aliados se allowedAllyIds + kb foram fornecidos
    if (kb != nullptr && !opts.allowedAllyIds.empty()) {
        for (std::size_t i = 0; i < opts.allowedAllyIds.size(); ++i) {
            UnitState u;
            u.side = TeamSide::Ally;
            u.slotIndex = static_cast<int>(i);
            u.isBackup = (i >= 4);
            u.characterId = opts.allowedAllyIds[i];
            if (const CharacterDef* def = kb->findCharacter(std::to_string(u.characterId))) {
                u.name = def->name;
                u.attribute = def->attribute;
            }
            state.allies.push_back(std::move(u));
        }
    }

    // 6. Habilidade Suprema (%) e Onda (A/B) via OCR
    if (ocr != nullptr) {
        const img::HsvRange supHsv = modalDimmed ? kSupremeWhiteDimHsv : kSupremeWhiteHsv;
        const cv::Mat supImg = img::preprocessForColoredOcr(frame, BattleLayout::kSupremeTextRoi, supHsv, 3.0, 12);
        if (!supImg.empty()) {
            const OcrResult supOcr = ocr->readTextPreprocessed(supImg, "0123456789%");
            if (supOcr.ok) {
                const auto pct = parseLeadingInt(supOcr.text);
                if (pct.has_value() && *pct >= 0 && *pct <= 100) {
                    state.supremeGaugeRatio = static_cast<double>(*pct) / 100.0;
                    state.supremeSkillReady = (*pct >= 100);
                }
            }
        }

        const img::HsvRange waveHsv = modalDimmed ? kWaveWhiteDimHsv : kWaveWhiteHsv;
        const cv::Mat waveImg = img::preprocessForColoredOcr(frame, BattleLayout::kWaveRoi, waveHsv, 3.0, 12);
        if (!waveImg.empty()) {
            const OcrResult waveOcr = ocr->readTextPreprocessed(waveImg, "0123456789/Onda ");
            if (waveOcr.ok) {
                parseWavePair(waveOcr.text, state.waveCurrent, state.waveTotal);
            }
        }
    }

    return state;
}

CharacterDetailsSnapshot BattlePerception::analyzeCharacterDetailsModal(
    const cv::Mat& frame,
    const ScreenDetector& detector,
    IOcrEngine* ocr) const {
    CharacterDetailsSnapshot snap;
    if (frame.empty() || frame.type() != CV_8UC3) {
        return snap;
    }

    const MatchResult titleMatch = detector.findTemplate(
        frame, "battle/detalhes_personagem_title.png", kModalTitleThreshold, BattleLayout::kModalTitleRoi, false);
    snap.modalConfidence = titleMatch.confidence;
    if (!titleMatch.found) {
        return snap;
    }
    snap.modalOpen = true;

    // 1. 4 Losangos de Weak (x = 315, 334, 353, 372)
    int filledWeak = 0;
    int presentWeak = 0;
    for (int i = 0; i < 4; ++i) {
        const cv::Rect r = BattleLayout::modalWeakRect(i);
        const double redRatio = img::computeMaskRatio(frame, r, kModalWeakRedHsv);
        const cv::Scalar meanHsv = img::measureMeanHsv(frame, {r.x + 3, r.y + 3, r.width - 6, r.height - 6});
        if (redRatio >= kModalWeakFilledThreshold) {
            ++filledWeak;
            ++presentWeak;
        } else if (meanHsv[2] >= 0.0 && meanHsv[2] < 135.0) {
            // Losango vazio escuro sobre o fundo claro da ficha (V ~ 82 vs fundo V ~ 170)
            ++presentWeak;
        }
    }
    snap.weakCurrent = filledWeak;
    snap.weakMax = presentWeak;

    // 2. OCR de ATQ, DEF e PV (texto branco + vermelho)
    if (ocr != nullptr) {
        const cv::Mat atkImg = preprocessModalStatOcr(frame, BattleLayout::kModalAtkRoi);
        if (!atkImg.empty()) {
            const OcrResult res = ocr->readTextPreprocessed(atkImg, "0123456789/()-+");
            snap.rawAtkText = res.text;
            snap.atkTotal = parseLeadingInt(res.text);
        }

        const cv::Mat defImg = preprocessModalStatOcr(frame, BattleLayout::kModalDefRoi);
        if (!defImg.empty()) {
            const OcrResult res = ocr->readTextPreprocessed(defImg, "0123456789/()-+");
            snap.rawDefText = res.text;
            snap.defTotal = parseLeadingInt(res.text);
        }

        const cv::Mat hpImg = preprocessModalStatOcr(frame, BattleLayout::kModalHpRoi);
        if (!hpImg.empty()) {
            const OcrResult res = ocr->readTextPreprocessed(hpImg, "0123456789/()-+");
            snap.rawHpText = res.text;
            parseHpPair(res.text, snap.hpCurrent, snap.hpMax);
        }
    }

    // 3. 8 Slots de buffs (desvio-padrão de luminância na ROI interna 22x22)
    for (int i = 0; i < BattleLayout::kModalBuffCount; ++i) {
        const cv::Rect slot = BattleLayout::modalBuffRect(i);
        const cv::Rect inner(slot.x + 2, slot.y + 2, slot.width - 4, slot.height - 4);
        const cv::Rect safe = img::clampRoi(frame, inner);
        if (safe.width <= 0 || safe.height <= 0) {
            continue;
        }
        cv::Mat gray;
        cv::cvtColor(frame(safe), gray, cv::COLOR_BGR2GRAY);
        cv::Scalar meanVal;
        cv::Scalar stdDevVal;
        cv::meanStdDev(gray, meanVal, stdDevVal);
        if (stdDevVal[0] >= kModalBuffStdDevThreshold) {
            snap.occupiedBuffIndices.push_back(i);
        }
    }
    snap.occupiedBuffSlots = static_cast<int>(snap.occupiedBuffIndices.size());

    return snap;
}

cv::Mat BattlePerception::renderBattleDebugOverlay(const cv::Mat& frame,
                                                   const BattleState& state,
                                                   const CharacterDetailsSnapshot& modal) const {
    cv::Mat out = frame.clone();
    if (out.empty()) {
        return out;
    }

    // 7 Cartas
    for (int i = 0; i < 7; ++i) {
        const auto& c = state.hand[static_cast<std::size_t>(i)];
        const cv::Rect r = BattleLayout::cardSlotRect(i);
        const cv::Scalar color = c.occupied ? cv::Scalar(0, 230, 0) : cv::Scalar(0, 0, 220);
        cv::rectangle(out, r, color, 2);

        std::ostringstream lbl;
        if (c.isEnergyCard) {
            lbl << "ENR";
        } else if (c.ownerCharacterId > 0) {
            lbl << c.ownerCharacterId;
        } else {
            lbl << "?";
        }
        lbl << " " << c.starRank << "*";
        if (c.hasUniversalWeak) {
            lbl << " W!";
        }
        cv::putText(out, lbl.str(), {r.x + 2, r.y - 6}, cv::FONT_HERSHEY_SIMPLEX, 0.45, color, 1, cv::LINE_AA);

        char confBuf[16];
        std::snprintf(confBuf, sizeof(confBuf), "%.2f", c.matchConfidence);
        cv::putText(out, confBuf, {r.x + 2, r.y + r.height + 14}, cv::FONT_HERSHEY_SIMPLEX, 0.4, color, 1, cv::LINE_AA);
    }

    // 4 Slots VAZIO
    for (int i = 0; i < 4; ++i) {
        const cv::Rect r = BattleLayout::vazioSlotRect(i);
        const double ratio = img::computeMaskRatio(frame, r, kVazioBlueHsv);
        const bool free = (ratio >= kVazioBlueThreshold);
        const cv::Scalar color = free ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255);
        cv::rectangle(out, r, color, 2);
    }

    // Suprema e Onda
    cv::rectangle(out, BattleLayout::kSupremeTextRoi, cv::Scalar(255, 200, 0), 2);
    cv::putText(out,
                std::to_string(static_cast<int>(state.supremeGaugeRatio * 100.0 + 0.5)) + "%",
                {BattleLayout::kSupremeTextRoi.x, BattleLayout::kSupremeTextRoi.y - 4},
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 200, 0), 1, cv::LINE_AA);

    cv::rectangle(out, BattleLayout::kWaveRoi, cv::Scalar(255, 200, 0), 2);
    cv::putText(out,
                "W" + std::to_string(state.waveCurrent) + "/" + std::to_string(state.waveTotal),
                {BattleLayout::kWaveRoi.x, BattleLayout::kWaveRoi.y - 4},
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 200, 0), 1, cv::LINE_AA);

    // Modal Detalhes do Personagem
    if (modal.modalOpen) {
        cv::rectangle(out, BattleLayout::kModalTitleRoi, cv::Scalar(255, 255, 0), 2);
        for (int i = 0; i < 4; ++i) {
            const cv::Rect wr = BattleLayout::modalWeakRect(i);
            const cv::Scalar wc = (i < modal.weakCurrent) ? cv::Scalar(0, 0, 255) : cv::Scalar(200, 200, 200);
            cv::rectangle(out, wr, wc, 1);
        }
        cv::rectangle(out, BattleLayout::kModalAtkRoi, cv::Scalar(0, 255, 255), 1);
        cv::rectangle(out, BattleLayout::kModalDefRoi, cv::Scalar(0, 255, 255), 1);
        cv::rectangle(out, BattleLayout::kModalHpRoi, cv::Scalar(0, 255, 255), 1);

        for (int i = 0; i < BattleLayout::kModalBuffCount; ++i) {
            const bool occ = std::find(modal.occupiedBuffIndices.begin(), modal.occupiedBuffIndices.end(), i) !=
                             modal.occupiedBuffIndices.end();
            const cv::Scalar bc = occ ? cv::Scalar(0, 255, 0) : cv::Scalar(128, 128, 128);
            cv::rectangle(out, BattleLayout::modalBuffRect(i), bc, 1);
        }
    }

    return out;
}

}
