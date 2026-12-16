#include "core/CliOptions.hpp"

#include <iostream>
#include <string_view>

#include "core/Logger.hpp"

namespace tgbot {

namespace {

std::string resolveRoutinePath(std::string_view folder, std::string_view value) {
    if (value.ends_with(".json")) {
        return std::string(value);
    }
    return "config/" + std::string(folder) + "/" + std::string(value) + ".json";
}

}

void printCliHelp() {
    std::cout << "Uso: tgbot.exe [opcoes]\n\n"
              << "Opcoes:\n"
              << " --routine <nome|caminho>   Rotina em config/routines/<nome>.json (padrao: dailies)\n"
              << " --event <nome|caminho>     Evento em config/events/<nome>.json\n"
              << " --device <id>              Sobrescreve device_id do device.json\n"
              << " --config <caminho>         Caminho do device.json (padrao: config/device.json)\n"
              << " --debug                    Ativa logs em nivel DEBUG\n"
              << " -h, --help                 Exibe esta ajuda\n"
              << " --screenshot <arquivo.png> Salva 1 captura 1280x720 e encerra\n"
              << " --inspect <imagem.png>     Inspeciona 1 imagem offline (sem ADB) contra a rotina\n"
              << " --inspect-out <saida.png>  Caminho da imagem anotada (padrao: debug/inspect_<stem>.png)\n"
              << " --state <STATE_ID>         Forca inspecao das acoes de um estado especifico\n"
              << " --check-knowledge          Valida config/knowledge/ offline (sem ADB) e encerra\n"
              << " --knowledge-dir <pasta>    Pasta da base de conhecimento (padrao: config/knowledge)\n"
              << " --inspect-battle <img.png> Inspeciona 1 frame de batalha offline (sem ADB)\n"
              << " --team <1..5>              Filtra cartas pelo time do roster em --inspect-battle/--simulate-battle\n"
              << " --catalog-buffs            Cataloga buffs desconhecidos em debug/unknown_buffs/\n"
              << " --simulate-battle <img.png> Planeja turno e estima % de vitoria offline (sem ADB)\n"
              << " --mode <id>                Modo de jogo (padrao: provacao_infinita em --simulate-battle, modo_livre em --suggest-team)\n"
              << " --objective <win|stars|nuke> Objetivo tatico para --simulate-battle (padrao: win)\n"
              << " --rollouts <N>             Numero de rollouts Monte Carlo (padrao: 200)\n"
              << " --record-session           Grava sessao JSON ao rodar --simulate-battle\n"
              << " --sessions-dir <pasta>     Pasta de saida das sessoes (padrao: data/combat_sessions)\n"
              << " --suggest-team             Sugere melhor(es) time(s) offline (sem ADB) para --mode\n"
              << " --enemies <lista>          Atributos ou IDs separados por virgula (ex.: speed,skill,wit)\n"
              << " --enemies-from-battle <img> Extrai inimigos de 1 print de batalha para --suggest-team\n"
              << " --faction <nome>           Filtro opcional de faccao (ex.: aogiri, anteiku, ccg)\n"
              << " --require-chars <ids>      IDs obrigatorios separados por virgula\n"
              << " --top <N>                  Quantidade de times recomendados (padrao: 3)\n"
              << " --json                     Saida JSON estruturada em --suggest-team / --simulate-battle\n"
              << " --tactical-battle          Executa batalha tatica ao vivo via ADB sob demanda\n"
              << " --dry-run                  Em --tactical-battle, planeja sem enviar toques ao ADB\n"
              << " --stage-label <texto>      Rotulo opcional da fase/andar para gravacao de sessao\n"
              << " --max-loop <N>             Teto de iteracoes em --tactical-battle (padrao: 40)\n";
}

std::optional<CliOptions> parseCliArgs(int argc, char* argv[]) {
    CliOptions opts;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);

        if (arg == "-h" || arg == "--help") {
            opts.showHelp = true;
            return opts;
        }
        if (arg == "--debug") {
            opts.debug = true;
            continue;
        }
        if (arg == "--check-knowledge") {
            opts.checkKnowledge = true;
            continue;
        }
        if (arg == "--catalog-buffs") {
            opts.catalogBuffs = true;
            continue;
        }
        if (arg == "--record-session") {
            opts.recordSession = true;
            continue;
        }
        if (arg == "--suggest-team") {
            opts.suggestTeam = true;
            continue;
        }
        if (arg == "--tactical-battle") {
            opts.tacticalBattle = true;
            continue;
        }
        if (arg == "--dry-run") {
            opts.dryRun = true;
            continue;
        }
        if (arg == "--json") {
            opts.jsonOutput = true;
            continue;
        }
        if (arg == "--read-screen") {
            opts.readScreen = true;
            continue;
        }

        auto nextValue = [&](std::string_view flag) -> std::optional<std::string_view> {
            if (i + 1 >= argc) {
                Logger::instance().error("Faltou valor apos o argumento: " + std::string(flag));
                return std::nullopt;
            }
            return std::string_view(argv[++i]);
        };

        if (arg == "--routine") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.routinePath = resolveRoutinePath("routines", *val);
        } else if (arg == "--event") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.routinePath = resolveRoutinePath("events", *val);
        } else if (arg == "--device") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.deviceOverride = std::string(*val);
        } else if (arg == "--config") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.configPath = std::string(*val);
        } else if (arg == "--screenshot") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.screenshotOut = std::string(*val);
        } else if (arg == "--inspect") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.inspectImage = std::string(*val);
        } else if (arg == "--inspect-out") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.inspectOut = std::string(*val);
        } else if (arg == "--state") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.inspectState = std::string(*val);
        } else if (arg == "--knowledge-dir") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.knowledgeDir = std::string(*val);
        } else if (arg == "--inspect-battle") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.inspectBattleImage = std::string(*val);
        } else if (arg == "--simulate-battle") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.simulateBattlePath = std::string(*val);
        } else if (arg == "--image") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.readScreenImage = std::string(*val);
        } else if (arg == "--enemy-pc") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            try {
                opts.enemyPc = std::stoi(std::string(*val));
            } catch (...) {
                Logger::instance().error("Valor invalido para --enemy-pc: " + std::string(*val));
                return std::nullopt;
            }
        } else if (arg == "--enemy-stats") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.enemyStatsSpec = std::string(*val);
        } else if (arg == "--enemy-attrs") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.enemyAttrsSpec = std::string(*val);
        } else if (arg == "--mode") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.battleModeId = std::string(*val);
        } else if (arg == "--objective") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.battleObjective = std::string(*val);
        } else if (arg == "--rollouts") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            try {
                opts.mcRollouts = std::stoi(std::string(*val));
            } catch (...) {
                Logger::instance().error("Valor invalido para --rollouts: " + std::string(*val));
                return std::nullopt;
            }
        } else if (arg == "--sessions-dir") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.sessionsDir = std::string(*val);
        } else if (arg == "--enemies") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.enemiesSpec = std::string(*val);
        } else if (arg == "--enemies-from-battle") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.enemiesFromBattleImage = std::string(*val);
        } else if (arg == "--faction") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.factionFilter = std::string(*val);
        } else if (arg == "--require-chars") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.requiredCharsSpec = std::string(*val);
        } else if (arg == "--top") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            try {
                opts.suggestTop = std::stoi(std::string(*val));
            } catch (...) {
                Logger::instance().error("Valor invalido para --top: " + std::string(*val));
                return std::nullopt;
            }
        } else if (arg == "--stage-label") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            opts.stageLabel = std::string(*val);
        } else if (arg == "--max-loop") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            try {
                opts.maxLoopIterations = std::stoi(std::string(*val));
            } catch (...) {
                Logger::instance().error("Valor invalido para --max-loop: " + std::string(*val));
                return std::nullopt;
            }
        } else if (arg == "--team") {
            const auto val = nextValue(arg);
            if (!val) return std::nullopt;
            try {
                opts.inspectBattleTeam = std::stoi(std::string(*val));
            } catch (...) {
                Logger::instance().error("Valor invalido para --team: " + std::string(*val));
                return std::nullopt;
            }
        } else {
            Logger::instance().error("Argumento desconhecido: " + std::string(arg));
            return std::nullopt;
        }
    }

    return opts;
}

}