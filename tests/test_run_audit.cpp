#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <opencv2/core/mat.hpp>

#include "core/RunAudit.hpp"

namespace {

int gFailures = 0;

void check(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
    }
}

cv::Mat makeDummyFrame(int w, int h, cv::Scalar bgr) {
    return cv::Mat(h, w, CV_8UC3, bgr);
}

void testNearMissOnlyDoesNotTriggerHasIssues(const std::filesystem::path& tmpDir) {
    tgbot::RunAudit audit(tmpDir);
    audit.beginRun("full_run", "mon", "12:00");

    const cv::Mat frame = makeDummyFrame(1280, 720, cv::Scalar(30, 40, 50));
    // 10 unique near-misses -> global cap of 8 PNGs; duplicate key updates peak_conf
    audit.recordNearMiss("EVENT_SCREEN", 12, "common/red_alert_core.png", 0.76, 0.80, frame);
    audit.recordNearMiss("EVENT_SCREEN", 12, "common/red_alert_core.png", 0.79, 0.80, frame);
    // Ignored: @red_alert and below threshold - 0.05
    audit.recordNearMiss("EVENT_SCREEN", 13, "@red_alert", 0.78, 0.80, frame);
    audit.recordNearMiss("EVENT_SCREEN", 14, "common/foo.png", 0.70, 0.80, frame);
    for (int i = 1; i <= 9; ++i) {
        audit.recordNearMiss("LOBBY", i, "common/tpl_" + std::to_string(i) + ".png", 0.81, 0.85, frame);
    }

    tgbot::RunAudit::FinalizeSummary s;
    s.endReason = "Success";
    s.durationSec = 10.5;
    s.iterations = 5;
    s.totalActions = 4;
    check(audit.finalize(s), "finalize(near_miss_only) deve retornar true");

    std::ifstream ifs(tmpDir / "run_audit.json");
    nlohmann::json j = nlohmann::json::parse(ifs);
    check(j["summary"]["has_issues"] == false, "near_miss sozinho nao deve ativar has_issues");
    check(j["summary"]["near_miss_count"] == 10, "esperado 10 near_misses unicos");
    check(j["near_misses"][0]["occurrences"] == 2, "dedup near_miss deve contar 2 ocorrencias");
    check(j["near_misses"][0]["peak_conf"] == 0.79, "dedup near_miss deve guardar peak_conf 0.79");

    int pngCount = 0;
    for (const auto& nm : j["near_misses"]) {
        if (nm.contains("snapshot")) {
            ++pngCount;
            check(std::filesystem::exists(nm["snapshot"].get<std::string>()), "PNG near_miss deve existir");
        }
    }
    check(pngCount == 8, "teto global de 8 PNGs para near_miss deve ser respeitado");
}

void testFullAuditFlow(const std::filesystem::path& tmpDir) {
    // 1. Seed stale file to verify beginRun() cleans directory
    std::filesystem::create_directories(tmpDir);
    {
        std::ofstream stale(tmpDir / "stale_old.txt");
        stale << "old";
    }

    tgbot::RunAudit audit(tmpDir);
    audit.beginRun("full_run", "sun", "13:25");
    check(!std::filesystem::exists(tmpDir / "stale_old.txt"), "beginRun deve limpar arquivos antigos");

    const cv::Mat f1 = makeDummyFrame(1280, 720, cv::Scalar(10, 20, 30));
    const cv::Mat f2 = makeDummyFrame(1280, 720, cv::Scalar(40, 50, 60));
    const cv::Mat f3 = makeDummyFrame(1280, 720, cv::Scalar(70, 80, 90));

    audit.recordLobbyEntry(f1);
    audit.recordLobbyEntry(f2); // must keep first

    // OCR low-conf: 3 occurrences, cap 2 snapshots (each = full + roi = 4 files)
    const cv::Rect ocrRoi(850, 550, 245, 32);
    audit.recordOcrIssue("ocr_low_conf", "RESGATE_RC_SCREEN", 2, "3 decomposicdo 48 / 143", 0.60, 0.65, ocrRoi, f1);
    audit.recordOcrIssue("ocr_low_conf", "RESGATE_RC_SCREEN", 2, "3 decomposicdo 48 / 143", 0.61, 0.65, ocrRoi, f2);
    audit.recordOcrIssue("ocr_low_conf", "RESGATE_RC_SCREEN", 2, "3 decomposicdo 48 / 143", 0.59, 0.65, ocrRoi, f3);

    audit.recordVerifyRetry("COMBAT_HUB", 0, 1, 0.06, 4.0);
    audit.recordVerifyFailure("LOBBY", 0, 1.1, 1.5, f1, f2, {f1, f2, f3, f1});
    audit.recordWaitStableTimeout("EVENT_SCREEN", 20, 2500);
    audit.recordWaitUntilTimeout("COMISSAO_HUB", 1, "combat/comissao_urgente_perigo.png", 6000);
    audit.recordNearMiss("RECRUIT_SCREEN", 1, "recruit/btn_recrutar_x10_bilhete.png", 0.87, 0.88, f2);
    audit.recordAnomalyHalt("Estagnacao C2", "LOBBY", "action[0]", "LOBBY", "debug/anomalies/x.png", "debug/crash_dump");
    audit.recordLobbyExit(f3);

    // Unexpected transition: 3 occurrences, cap 2 snapshots (each = up to 5 pre + 1 post)
    audit.recordUnexpectedTransition("WORLD_BOSS_SCREEN", 4, "Desafiando chefe",
                                     {"FORMATION_SCREEN", "BATTLE_ACTIVE"}, "WORLD_BOSS_SCREEN",
                                     {f1, f2, f3, f1, f2, f3}, f2);
    audit.recordUnexpectedTransition("WORLD_BOSS_SCREEN", 4, "Desafiando chefe",
                                     {"FORMATION_SCREEN", "BATTLE_ACTIVE"}, "WORLD_BOSS_SCREEN",
                                     {f1, f2, f3, f1, f2}, f3);
    audit.recordUnexpectedTransition("WORLD_BOSS_SCREEN", 4, "Desafiando chefe",
                                     {"FORMATION_SCREEN", "BATTLE_ACTIVE"}, "WORLD_BOSS_SCREEN",
                                     {f1, f2}, f1);

    // Empty visit after alert: 3 occurrences, cap 2 snapshots (each = up to 3 pre + entry + exit)
    audit.recordEmptyVisitAfterAlert("LOBBY", 10, "Recrutar", "RECRUIT_SCREEN",
                                     {f1, f2, f3, f1}, f2, f3);
    audit.recordEmptyVisitAfterAlert("LOBBY", 10, "Recrutar", "RECRUIT_SCREEN",
                                     {f1, f2, f3}, f2, f3);
    audit.recordEmptyVisitAfterAlert("LOBBY", 10, "Recrutar", "RECRUIT_SCREEN",
                                     {f1}, f2, f3);

    tgbot::RunAudit::FinalizeSummary s;
    s.endReason = "AnomalyHalt";
    s.durationSec = 123.4;
    s.iterations = 42;
    s.totalActions = 31;
    s.fastPathHits = 39;
    s.fullScanFallbacks = 1;
    s.verifyRetries = 1;
    s.verifyFailures = 1;
    s.ocrLowConfSkips = 3;
    s.unexpectedTransitions = 3;
    s.emptyVisitsAfterAlert = 3;
    s.waitStableTimeouts = 1;
    s.waitUntilTimeouts = 1;
    s.topStates = {{"LOBBY", 40.0, 32.4, 5, 10}};

    check(audit.finalize(s), "finalize(full_flow) deve retornar true");

    const auto jsonPath = tmpDir / "run_audit.json";
    check(std::filesystem::exists(jsonPath), "run_audit.json deve existir");

    std::ifstream ifs(jsonPath);
    nlohmann::json j = nlohmann::json::parse(ifs);

    check(j["routine_name"] == "full_run", "routine_name incorreto");
    check(j["end_reason"] == "AnomalyHalt", "end_reason incorreto");
    check(j["summary"]["has_issues"] == true, "has_issues deve ser true");
    check(j["summary"]["ocr_low_conf_skips"] == 3, "ocr_low_conf_skips deve ser 3");
    check(j["summary"]["unexpected_transitions"] == 3, "unexpected_transitions deve ser 3");
    check(j["summary"]["empty_visits_after_alert"] == 3, "empty_visits_after_alert deve ser 3");
    check(j["summary"]["verify_retries"] == 1, "verify_retries deve ser 1");
    check(j["summary"]["verify_failures"] == 1, "verify_failures deve ser 1");
    check(j["summary"]["near_miss_count"] == 1, "near_miss_count deve ser 1");

    check(std::filesystem::exists(j["lobby_snapshots"]["lobby_entry"].get<std::string>()), "lobby_entry.png deve existir");
    check(std::filesystem::exists(j["lobby_snapshots"]["lobby_exit"].get<std::string>()), "lobby_exit.png deve existir");

    // Verify all referenced snapshots exist physically
    bool sawUnexpected = false;
    bool sawEmptyVisit = false;
    for (const auto& is : j["issues"]) {
        if (is["kind"] == "ocr_low_conf") {
            check(is["occurrences"] == 3, "ocr_low_conf deve ter 3 ocorrencias");
            check(is["snapshots"].size() == 4, "ocr_low_conf deve ter cap de 2 pares (4 PNGs)");
        } else if (is["kind"] == "unexpected_transition") {
            sawUnexpected = true;
            check(is["occurrences"] == 3, "unexpected_transition deve ter 3 ocorrencias");
            check(is["pre_snapshots"].size() == 10, "unexpected_transition cap 2x5 = 10 pre_snapshots");
            for (const auto& sp : is["pre_snapshots"]) {
                check(std::filesystem::exists(sp.get<std::string>()), "pre_snapshot deve existir");
            }
            check(std::filesystem::exists(is["post_snapshot"].get<std::string>()), "post_snapshot deve existir");
        } else if (is["kind"] == "empty_visit_after_alert") {
            sawEmptyVisit = true;
            check(is["occurrences"] == 3, "empty_visit_after_alert deve ter 3 ocorrencias");
            check(is["pre_snapshots"].size() == 6, "empty_visit_after_alert cap 2x3 = 6 pre_snapshots");
            for (const auto& sp : is["pre_snapshots"]) {
                check(std::filesystem::exists(sp.get<std::string>()), "empty pre_snapshot deve existir");
            }
            check(std::filesystem::exists(is["entry_snapshot"].get<std::string>()), "entry_snapshot deve existir");
            check(std::filesystem::exists(is["exit_snapshot"].get<std::string>()), "exit_snapshot deve existir");
        }
        if (is.contains("snapshots")) {
            for (const auto& sp : is["snapshots"]) {
                check(std::filesystem::exists(sp.get<std::string>()), "snapshot referenciado deve existir: " + sp.get<std::string>());
            }
        }
    }
    check(sawUnexpected, "issues deve conter unexpected_transition");
    check(sawEmptyVisit, "issues deve conter empty_visit_after_alert");
}

} // namespace

int runRunAuditTests() {
    gFailures = 0;
    const auto baseTmp = std::filesystem::temp_directory_path() / "tgbot_test_run_audit";
    std::error_code ec;
    std::filesystem::remove_all(baseTmp, ec);

    testNearMissOnlyDoesNotTriggerHasIssues(baseTmp / "case1");
    testFullAuditFlow(baseTmp / "case2");

    std::filesystem::remove_all(baseTmp, ec);

    if (gFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de RunAudit passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests: " << gFailures << " falha(s).\n";
    return 1;
}
