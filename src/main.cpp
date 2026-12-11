#include <filesystem>
#include "tactical/KnowledgeBase.hpp"
#include <csignal>
#include <string>

#include <opencv2/imgcodecs.hpp>

#include "core/AdbController.hpp"
#include "core/CliOptions.hpp"
#include "core/ConfigLoader.hpp"
#include "core/Logger.hpp"
#include "core/Randomizer.hpp"
#include "core/StatusTracker.hpp"
#include "fsm/RoutineDef.hpp"
#include "fsm/StateMachine.hpp"
#include "fsm/AutoCombatHandler.hpp"
#include "vision/ScreenDetector.hpp"
#include "vision/TesseractOcrEngine.hpp"

namespace {
tgbot::StateMachine* g_activeFsm = nullptr;

void handleSignal(int) {
    if (g_activeFsm != nullptr) {
        g_activeFsm->requestStop();
    }
}
}

int main(int argc, char* argv[]) {
    auto& log = tgbot::Logger::instance();

    const auto cliOpt = tgbot::parseCliArgs(argc, argv);
    if (!cliOpt.has_value()) {
        tgbot::printCliHelp();
        return 1;
    }
    if (cliOpt->showHelp) {
        tgbot::printCliHelp();
        return 0;
    }
    if (cliOpt->debug) {
        log.setLevel(tgbot::LogLevel::Debug);
    }
    if (cliOpt->checkKnowledge) {
        tgbot::KnowledgeBase kb;
        if (!kb.loadFromDir(cliOpt->knowledgeDir)) {
            log.error("Falha ao carregar KnowledgeBase em: " + cliOpt->knowledgeDir);
            return 1;
        }

        const tgbot::KnowledgeValidationReport report = kb.validate();
        for (const auto& w : report.warnings) {
            log.warn("[Knowledge] " + w);
        }
        for (const auto& e : report.errors) {
            log.error("[Knowledge] " + e);
        }

        log.info("Knowledge check (" + cliOpt->knowledgeDir + "): " +
                 std::to_string(kb.characterCount()) + " personagens, " +
                 std::to_string(kb.supremeSkillCount()) + " supremas, " +
                 std::to_string(kb.roster().teams.size()) + " times, " +
                 std::to_string(kb.potentialSetCount()) + " sets, " +
                 std::to_string(kb.modeCount()) + " modos, " +
                 std::to_string(kb.strategicItemCount()) + " itens estrategicos, " +
                 std::to_string(kb.specialCellCount()) + " celulas especiais, " +
                 std::to_string(kb.parsedSkillCount()) + " skills parseadas | " +
                 "erros=" + std::to_string(report.errors.size()) +
                 " | avisos=" + std::to_string(report.warnings.size()));
        return report.ok() ? 0 : 1;
    }

    auto cfgOpt = tgbot::ConfigLoader::loadDeviceConfig(cliOpt->configPath);
    if (!cfgOpt.has_value()) {
        return 1;
    }
    if (!cliOpt->deviceOverride.empty()) {
        cfgOpt->deviceId = cliOpt->deviceOverride;
    }

    if (!cliOpt->inspectImage.empty()) {
        const auto routineOpt = tgbot::loadRoutineFromFile(cliOpt->routinePath);
        if (!routineOpt.has_value()) {
            return 1;
        }

        const cv::Mat frame = cv::imread(cliOpt->inspectImage, cv::IMREAD_COLOR);
        if (frame.empty()) {
            log.error("Falha ao abrir imagem para --inspect: " + cliOpt->inspectImage);
            return 1;
        }

        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir(cfgOpt->templatesDir);

        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");

        std::filesystem::path outPath;
        if (!cliOpt->inspectOut.empty()) {
            outPath = std::filesystem::path(cliOpt->inspectOut);
        } else {
            const std::filesystem::path inPath(cliOpt->inspectImage);
            outPath = std::filesystem::path("debug") / ("inspect_" + inPath.stem().string() + ".png");
        }
        if (outPath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(outPath.parent_path(), ec);
        }

        const bool ok = tgbot::StateMachine::inspectImage(
            frame, *routineOpt, detector, ocrReady ? &ocrEngine : nullptr,
            outPath, cliOpt->inspectState);
        return ok ? 0 : 1;
    }

    tgbot::AdbController adb(cfgOpt->adbPath, cfgOpt->deviceId);
    if (!adb.checkConnection()) {
        log.error("Emulador nao conectado: " + cfgOpt->deviceId);
        return 1;
    }

    if (!cliOpt->screenshotOut.empty()) {
        const cv::Mat frame = adb.captureScreen();
        if (frame.empty()) {
            log.error("Falha ao capturar tela para screenshot");
            return 1;
        }
        const std::filesystem::path outPath(cliOpt->screenshotOut);
        if (outPath.has_parent_path()) {
            std::filesystem::create_directories(outPath.parent_path());
        }
        if (!cv::imwrite(outPath.string(), frame)) {
            log.error("Falha ao salvar imagem em: " + outPath.string());
            return 1;
        }
        log.info("Screenshot salva (" + std::to_string(frame.cols) + "x" +
                 std::to_string(frame.rows) + "): " + outPath.string());
        return 0;
    }

    log.enableFileOutput("logs/latest.log", true);

    const auto routineOpt = tgbot::loadRoutineFromFile(cliOpt->routinePath);
    if (!routineOpt.has_value()) {
        return 1;
    }

    tgbot::ScreenDetector detector;
    detector.loadTemplatesFromDir(cfgOpt->templatesDir);

    tgbot::Randomizer rng;
    tgbot::AutoCombatHandler autoCombat("battle/auto_off.png");
    tgbot::TesseractOcrEngine ocrEngine;
    const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");
    tgbot::StatusTracker statusTracker(
        cfgOpt->telemetryUrl, cfgOpt->telemetryToken, cfgOpt->telemetryHeartbeatSec);
    tgbot::StateMachine fsm(
        adb, detector, rng, &autoCombat, ocrReady ? &ocrEngine : nullptr,
        statusTracker.isEnabled() ? &statusTracker : nullptr);

    g_activeFsm = &fsm;
    std::signal(SIGINT, handleSignal);

    const tgbot::RunResult result = fsm.run(*routineOpt, 0);
    g_activeFsm = nullptr;
    statusTracker.shutdown();

    return static_cast<int>(result);

}