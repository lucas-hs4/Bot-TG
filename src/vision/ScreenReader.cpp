#include "vision/ScreenReader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <sstream>

#include <opencv2/imgproc.hpp>

#include "tactical/CombatPlanner.hpp"
#include "vision/BattlePerception.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"

namespace tgbot {

namespace {

cv::Rect clampRoi(const cv::Rect& r, const cv::Mat& img) noexcept {
    const int x = std::clamp(r.x, 0, img.cols);
    const int y = std::clamp(r.y, 0, img.rows);
    const int w = std::clamp(r.width, 0, img.cols - x);
    const int h = std::clamp(r.height, 0, img.rows - y);
    return cv::Rect(x, y, w, h);
}

std::string normalizeAsciiLower(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == 0xC3 && i + 1 < raw.size()) {
            const unsigned char c2 = static_cast<unsigned char>(raw[++i]);
            switch (c2) {
                case 0x80: case 0x81: case 0x82: case 0x83:
                case 0xA0: case 0xA1: case 0xA2: case 0xA3:
                    out.push_back('a'); break;
                case 0x87: case 0xA7:
                    out.push_back('c'); break;
                case 0x88: case 0x89: case 0x8A:
                case 0xA8: case 0xA9: case 0xAA:
                    out.push_back('e'); break;
                case 0x8C: case 0x8D: case 0x8E:
                case 0xAC: case 0xAD: case 0xAE:
                    out.push_back('i'); break;
                case 0x92: case 0x93: case 0x94: case 0x95:
                case 0xB2: case 0xB3: case 0xB4: case 0xB5:
                    out.push_back('o'); break;
                case 0x99: case 0x9A: case 0x9B:
                case 0xB9: case 0xBA: case 0xBB:
                    out.push_back('u'); break;
                default:
                    out.push_back(' '); break;
            }
        } else if (c < 128) {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else {
            out.push_back(' ');
        }
    }
    return out;
}

std::string trimCopy(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

// Pre-processa ROI com texto claro ou colorido (vermelho/verde/amarelo/branco) sobre fundo escuro
// usando o canal V do HSV (max(R,G,B)) + Otsu invertido (texto preto sobre fundo branco para Tesseract).
cv::Mat preprocessBrightOrColoredText(const cv::Mat& bgr, const cv::Rect& roi, int scale = 3) {
    const cv::Rect safe = clampRoi(roi, bgr);
    if (safe.width <= 0 || safe.height <= 0) {
        return {};
    }
    cv::Mat crop = bgr(safe);
    cv::Mat hsv;
    cv::cvtColor(crop, hsv, cv::COLOR_BGR2HSV);
    std::vector<cv::Mat> ch;
    cv::split(hsv, ch);
    cv::Mat vChan = ch[2];

    cv::Mat upscaled;
    cv::resize(vChan, upscaled, cv::Size(), static_cast<double>(scale), static_cast<double>(scale),
               cv::INTER_CUBIC);

    cv::Mat bin;
    cv::threshold(upscaled, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    cv::Mat padded;
    cv::copyMakeBorder(bin, padded, 8, 8, 8, 8, cv::BORDER_CONSTANT, cv::Scalar(255));
    return padded;
}

std::string readText(IOcrEngine* ocr,
                     const cv::Mat& frame,
                     const cv::Rect& roi,
                     const std::string& whitelist = "",
                     int psm = 7) {
    if (ocr == nullptr) {
        return {};
    }
    const cv::Mat prep = preprocessBrightOrColoredText(frame, roi, 3);
    if (prep.empty()) {
        return {};
    }
    const OcrResult r = (psm == 6)
                            ? ocr->readTextPreprocessedBlock(prep, whitelist)
                            : ocr->readTextPreprocessed(prep, whitelist);
    return trimCopy(r.text);
}

double meanBorderBrightness(const cv::Mat& frame, const cv::Rect& tabRect) {
    const cv::Rect safe = clampRoi(tabRect, frame);
    if (safe.width < 10 || safe.height < 10) {
        return 0.0;
    }
    cv::Mat gray;
    cv::cvtColor(frame(safe), gray, cv::COLOR_BGR2GRAY);
    const double topMean = cv::mean(gray.rowRange(0, 3))[0];
    const double botMean = cv::mean(gray.rowRange(gray.rows - 3, gray.rows))[0];
    const double leftMean = cv::mean(gray.colRange(0, 3))[0];
    return (topMean + botMean + leftMean) / 3.0;
}

std::string detectArenaTabMode(const cv::Mat& frame, IOcrEngine* ocr) {
    // Aba 0 ("Arena"): [18, 115, 206, 68]
    // Aba 1 ("HAB/FOR/VEL Arena"): [18, 194, 206, 68]
    const double tab0Border = meanBorderBrightness(frame, cv::Rect(18, 115, 206, 68));
    const double tab1Border = meanBorderBrightness(frame, cv::Rect(18, 194, 206, 68));

    if (tab1Border > tab0Border + 8.0) {
        const std::string tab1Text = normalizeAsciiLower(
            readText(ocr, frame, cv::Rect(28, 205, 130, 42), "", 7));
        if (tab1Text.find("for") != std::string::npos) {
            return "arena_atributo_for";
        }
        if (tab1Text.find("vel") != std::string::npos) {
            return "arena_atributo_vel";
        }
        if (tab1Text.find("hab") != std::string::npos) {
            return "arena_atributo_hab";
        }
        // Fallback por cor dominante da aba 1 (verde=HAB, vermelho=FOR, azul=VEL)
        const std::string attr = ScreenReader::classifyAttributeDiamondHsv(frame, cv::Rect(160, 205, 50, 45));
        if (attr == "strength") return "arena_atributo_for";
        if (attr == "speed")    return "arena_atributo_vel";
        return "arena_atributo_hab";
    }
    return "arena";
}

bool hasRedCloseButton(const cv::Mat& frame, const cv::Rect& roi) {
    const cv::Rect safe = clampRoi(roi, frame);
    if (safe.width <= 0 || safe.height <= 0) {
        return false;
    }
    cv::Mat hsv;
    cv::cvtColor(frame(safe), hsv, cv::COLOR_BGR2HSV);
    int redPixels = 0;
    for (int y = 0; y < hsv.rows; ++y) {
        const auto* row = hsv.ptr<cv::Vec3b>(y);
        for (int x = 0; x < hsv.cols; ++x) {
            const int h = row[x][0];
            const int s = row[x][1];
            const int v = row[x][2];
            if ((h <= 10 || h >= 165) && s >= 120 && v >= 100) {
                ++redPixels;
            }
        }
    }
    return redPixels >= 60;
}

} // namespace

std::optional<int> ScreenReader::parseCompactNumber(const std::string& raw) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    bool hasK = false;
    for (char ch : raw) {
        if (ch >= '0' && ch <= '9') {
            cleaned.push_back(ch);
        } else if (ch == '.' || ch == ',') {
            cleaned.push_back('.');
        } else if (ch == 'K' || ch == 'k') {
            hasK = true;
        }
    }
    if (cleaned.empty()) {
        return std::nullopt;
    }
    // Remove pontos duplicados mantendo apenas o ultimo se houver K
    if (!hasK) {
        std::string digitsOnly;
        for (char c : cleaned) {
            if (c >= '0' && c <= '9') {
                digitsOnly.push_back(c);
            }
        }
        if (digitsOnly.empty()) {
            return std::nullopt;
        }
        try {
            return std::stoi(digitsOnly);
        } catch (...) {
            return std::nullopt;
        }
    }
    try {
        const double val = std::stod(cleaned) * 1000.0;
        if (!std::isfinite(val) || val <= 0.0) {
            return std::nullopt;
        }
        return static_cast<int>(std::llround(val));
    } catch (...) {
        return std::nullopt;
    }
}

std::string ScreenReader::classifyAttributeDiamondHsv(const cv::Mat& frame, const cv::Rect& roi) {
    const cv::Rect safe = clampRoi(roi, frame);
    if (safe.width <= 0 || safe.height <= 0) {
        return "unknown";
    }
    cv::Mat hsv;
    cv::cvtColor(frame(safe), hsv, cv::COLOR_BGR2HSV);

    // Calibracao real (OpenCV H in [0..179]):
    // strength (FOR, vermelho): H <= 8 ou H >= 165 (medido ~1.2-1.5)
    // psyche   (PSI, dourado):  H in [9..35]       (medido ~15.5)
    // skill    (HAB, verde):    H in [55..90]      (medido ~76.6-76.7)
    // speed    (VEL, azul):     H in [91..118]     (medido ~104.3)
    // wit      (INT, roxo):     H in [119..155]    (medido ~134.9)
    // dst      (DES, magenta):  H in [156..164]
    std::array<int, 6> votes{0, 0, 0, 0, 0, 0};
    for (int y = 0; y < hsv.rows; ++y) {
        const auto* row = hsv.ptr<cv::Vec3b>(y);
        for (int x = 0; x < hsv.cols; ++x) {
            const int h = row[x][0];
            const int s = row[x][1];
            const int v = row[x][2];
            if (s < 70 || v < 60) {
                continue;
            }
            if (h <= 8 || h >= 165) {
                ++votes[0]; // strength
            } else if (h <= 35) {
                ++votes[1]; // psyche
            } else if (h >= 55 && h <= 90) {
                ++votes[2]; // skill
            } else if (h >= 91 && h <= 118) {
                ++votes[3]; // speed
            } else if (h >= 119 && h <= 155) {
                ++votes[4]; // wit
            } else if (h >= 156 && h <= 164) {
                ++votes[5]; // dst
            }
        }
    }

    static constexpr std::array<const char*, 6> kNames = {
        "strength", "psyche", "skill", "speed", "wit", "dst"
    };
    int bestIdx = -1;
    int bestVotes = 25;
    for (int i = 0; i < 6; ++i) {
        if (votes[static_cast<std::size_t>(i)] > bestVotes) {
            bestVotes = votes[static_cast<std::size_t>(i)];
            bestIdx = i;
        }
    }
    return (bestIdx >= 0) ? std::string(kNames[static_cast<std::size_t>(bestIdx)]) : std::string("unknown");
}

ScreenReadResult ScreenReader::readScreen(const cv::Mat& frame,
                                          IOcrEngine* ocr,
                                          ScreenDetector* detector,
                                          const KnowledgeBase* kb) const {
    ScreenReadResult res;
    if (frame.empty() || frame.cols < 1200 || frame.rows < 700) {
        res.ok = false;
        res.message = "Frame invalido ou resolucao diferente de 1280x720.";
        return res;
    }

    // 1. Modal "Detalhes de inimigo" (Arena / Arena de Atributo) — testar antes das telas-pai!
    {
        const std::string title = normalizeAsciiLower(
            readText(ocr, frame, cv::Rect(525, 118, 235, 38), "", 7));
        if (title.find("detalhes") != std::string::npos &&
            (title.find("inimig") != std::string::npos || title.find("de ") != std::string::npos)) {
            res.screenType = "arena_enemy_details";
            res.suggestedMode = detectArenaTabMode(frame, ocr);
            res.enemyTotalPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(930, 345, 125, 38), "0123456789", 7));
            res.ourPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(320, 620, 105, 34), "0123456789", 7));

            // 5 losangos de atributo (4 titulares + 1 reforco)
            static constexpr std::array<int, 5> kCardDiamondX = {270, 410, 548, 686, 835};
            for (int cx : kCardDiamondX) {
                const std::string attr = classifyAttributeDiamondHsv(frame, cv::Rect(cx, 248, 28, 28));
                if (attr != "unknown") {
                    res.enemyAttributes.push_back(attr);
                }
            }
            res.enemyCount = static_cast<int>(res.enemyAttributes.size());
            res.assistantsLocked = (res.suggestedMode != "arena");
            res.message = "Modal Detalhes de inimigo lido com sucesso.";
            return res;
        }
    }

    // 2. Modal "Detalhes" PvE (Provacao Infinita / Confronto Dificil) — testar antes de Escalacao!
    {
        const std::string title = normalizeAsciiLower(
            readText(ocr, frame, cv::Rect(315, 115, 145, 42), "", 7));
        if (title.find("detalhes") != std::string::npos &&
            hasRedCloseButton(frame, cv::Rect(995, 112, 48, 42))) {
            res.screenType = "stage_enemy_details";
            res.suggestedMode = "provacao_infinita";
            res.selectedEnemyAttribute = classifyAttributeDiamondHsv(frame, cv::Rect(362, 355, 32, 32));
            res.selectedEnemyAtk = parseCompactNumber(
                readText(ocr, frame, cv::Rect(388, 450, 215, 32), "0123456789.K", 7));
            res.selectedEnemyDef = parseCompactNumber(
                readText(ocr, frame, cv::Rect(388, 484, 215, 32), "0123456789.K", 7));
            res.selectedEnemyHp = parseCompactNumber(
                readText(ocr, frame, cv::Rect(388, 518, 215, 32), "0123456789.K", 7));
            res.enemyTotalPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(1150, 584, 120, 36), "0123456789", 7));

            // Conta retratos visiveis na fileira (ate 4)
            static constexpr std::array<int, 4> kPortraitX = {375, 490, 603, 718};
            int count = 0;
            for (int px : kPortraitX) {
                const cv::Rect r = clampRoi(cv::Rect(px + 10, 245, 76, 76), frame);
                cv::Mat gray;
                cv::cvtColor(frame(r), gray, cv::COLOR_BGR2GRAY);
                cv::Scalar meanVal, stddevVal;
                cv::meanStdDev(gray, meanVal, stddevVal);
                if (stddevVal[0] > 28.0) {
                    ++count;
                }
            }
            res.enemyCount = count;
            res.message = "Modal Detalhes PvE lido com sucesso.";
            return res;
        }
    }

    // 3. Tela "Selecionar Oponente" (Arena / Arena de Atributo)
    {
        const std::string title = normalizeAsciiLower(
            readText(ocr, frame, cv::Rect(285, 120, 225, 36), "", 7));
        if (title.find("selecionar") != std::string::npos || title.find("oponente") != std::string::npos) {
            res.screenType = "arena_select_opponent";
            res.suggestedMode = detectArenaTabMode(frame, ocr);
            res.ourPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(320, 620, 105, 34), "0123456789", 7));

            static constexpr std::array<int, 3> kOppPcX = {332, 566, 800};
            for (int i = 0; i < 3; ++i) {
                const auto pc = parseCompactNumber(
                    readText(ocr, frame, cv::Rect(kOppPcX[static_cast<std::size_t>(i)], 450, 118, 34),
                             "0123456789", 7));
                if (pc.has_value() && *pc > 0) {
                    res.opponents.push_back(ArenaOpponentInfo{i, *pc});
                }
            }
            res.message = "Tela Selecionar Oponente lida com sucesso.";
            return res;
        }
    }

    // 4. Tela "Escalacao" (PvE ou Arena)
    {
        const std::string title = normalizeAsciiLower(
            readText(ocr, frame, cv::Rect(70, 50, 145, 40), "", 7));
        if (title.find("escala") != std::string::npos) {
            res.screenType = "formation_screen";
            const std::string rightHdr = normalizeAsciiLower(
                readText(ocr, frame, cv::Rect(965, 118, 220, 36), "", 7));
            const std::string saveBtn = normalizeAsciiLower(
                readText(ocr, frame, cv::Rect(905, 565, 335, 62), "", 7));

            if (saveBtn.find("salvar") != std::string::npos || rightHdr.find("assist") != std::string::npos) {
                res.isArenaFormation = true;
                res.suggestedMode = "arena";
                res.ourPc = parseCompactNumber(
                    readText(ocr, frame, cv::Rect(1038, 522, 115, 34), "0123456789", 7));
                res.message = "Tela Escalacao (Arena) lida com sucesso.";
                return res;
            }

            res.isArenaFormation = false;
            res.ourPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(888, 582, 120, 40), "0123456789", 7));
            res.enemyTotalPc = parseCompactNumber(
                readText(ocr, frame, cv::Rect(1150, 584, 120, 36), "0123456789", 7));

            // Bloco multi-linha de Regras Especiais (y=174..292, acima de Forca do Despertado)
            const std::string rulesRaw = readText(ocr, frame, cv::Rect(928, 174, 325, 118), "", 6);
            res.specialRulesText = rulesRaw;
            const std::string rulesNorm = normalizeAsciiLower(rulesRaw);

            if (rulesNorm.find("aogir") != std::string::npos) {
                res.detectedFaction = "Aogiri Tree";
                res.suggestedMode = "provacao_infinita";
            } else if (rulesNorm.find("anteiku") != std::string::npos) {
                res.detectedFaction = "Anteiku";
                res.suggestedMode = "provacao_infinita";
            } else if (rulesNorm.find("ccg") != std::string::npos ||
                       rulesNorm.find("investigador") != std::string::npos ||
                       rulesNorm.find("investigator") != std::string::npos) {
                res.detectedFaction = "CCG";
                res.suggestedMode = "provacao_infinita";
            } else if (rulesNorm.find("sem organizacao") != std::string::npos ||
                       rulesNorm.find("sem org") != std::string::npos ||
                       rulesNorm.find("no organization") != std::string::npos ||
                       rulesNorm.find("no org") != std::string::npos) {
                res.detectedFaction = "No Organization";
                res.suggestedMode = "provacao_infinita";
            } else if (rulesNorm.find(":re") != std::string::npos) {
                res.detectedFaction = ":re";
                res.suggestedMode = "provacao_infinita";
            } else if (rulesNorm.find("forca") != std::string::npos || rulesNorm.find("[for]") != std::string::npos) {
                res.suggestedMode = "provacao_infinita_for";
            } else if (rulesNorm.find("habilidade") != std::string::npos || rulesNorm.find("[hab]") != std::string::npos) {
                res.suggestedMode = "provacao_infinita_hab";
            } else if (rulesNorm.find("velocidade") != std::string::npos || rulesNorm.find("[vel]") != std::string::npos) {
                res.suggestedMode = "provacao_infinita_vel";
            } else {
                res.suggestedMode = "provacao_infinita";
            }

            res.message = "Tela Escalacao (PvE) lida com sucesso.";
            return res;
        }
    }

    // 5. Fallback: batalha ativa via BattlePerception
    if (detector != nullptr) {
        BattlePerception perception;
        const BattleState st = perception.analyzeBattleFrame(frame, *detector, ocr, kb, {});
        if (st.phase == BattlePhase::Planning || st.phase == BattlePhase::Animating) {
            res.screenType = "battle_active";
            res.waveCurrent = st.waveCurrent;
            res.waveTotal = st.waveTotal;
            int alive = 0;
            for (const auto& e : st.enemies) {
                if (e.isAlive() && !e.isBackup) {
                    ++alive;
                }
            }
            res.enemiesAlive = alive;
            res.handSummary = CombatPlanner::formatHandSummary(st, kb);
            res.message = "Batalha ativa detectada.";
            return res;
        }
    }

    res.screenType = "unknown";
    res.message = "Nenhuma tela de preparacao ou batalha reconhecida.";
    return res;
}

} // namespace tgbot
