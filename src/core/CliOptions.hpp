#pragma once

#include <optional>
#include <string>

namespace tgbot {

struct CliOptions {
    std::string configPath = "config/device.json";
    std::string routinePath = "config/routines/dailies.json";
    std::string deviceOverride;
    std::string screenshotOut;
    std::string inspectImage;
    std::string inspectOut;
    std::string inspectState;
    bool debug = false;
    bool showHelp = false;
    bool checkKnowledge = false;
    std::string knowledgeDir = "config/knowledge";
    std::string inspectBattleImage;
    int inspectBattleTeam = 0;
    bool catalogBuffs = false;
    std::string simulateBattlePath;
    std::string battleModeId;
    std::string battleObjective = "win";
    int mcRollouts = 200;
    bool recordSession = false;
    std::string sessionsDir = "data/combat_sessions";
    bool suggestTeam = false;
    std::string enemiesSpec;
    std::string enemiesFromBattleImage;
    std::string factionFilter;
    std::string requiredCharsSpec;
    int suggestTop = 3;
    bool tacticalBattle = false;
    bool dryRun = false;
    bool jsonOutput = false;
    std::string stageLabel;
    int maxLoopIterations = 40;
    bool readScreen = false;
    std::string readScreenImage;
    int enemyPc = 0;
    std::string enemyStatsSpec;
    std::string enemyAttrsSpec;
};

std::optional<CliOptions> parseCliArgs(int argc, char* argv[]);
void printCliHelp();

}