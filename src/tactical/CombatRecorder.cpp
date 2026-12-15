#include "tactical/CombatRecorder.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#include <nlohmann/json.hpp>

namespace tgbot {

namespace {

std::atomic<std::uint32_t> gSessionSeq{0};

std::string nowIsoTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tmLocal, "%Y-%m-%dT%H:%M:%S");
    return oss.str();
}

std::string nowFileTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tmLocal, "%Y-%m-%d_%H-%M-%S");
    return oss.str();
}

const char* attributeToString(AttributeId attr) noexcept {
    switch (attr) {
        case AttributeId::Strength: return "strength";
        case AttributeId::Skill:    return "skill";
        case AttributeId::Speed:    return "speed";
        case AttributeId::Psyche:   return "psyche";
        case AttributeId::Wit:      return "wit";
        case AttributeId::Dst:      return "dst";
        case AttributeId::Unknown:
        default:                    return "unknown";
    }
}

const char* actionTypeToString(SimActionType type) noexcept {
    switch (type) {
        case SimActionType::PlayCard:        return "PlayCard";
        case SimActionType::MoveCard:        return "MoveCard";
        case SimActionType::UseSupremeSkill: return "UseSupremeSkill";
        case SimActionType::Pass:
        default:                             return "Pass";
    }
}

std::string normalizeOutcome(const std::string& raw) {
    if (raw == "victory" || raw == "defeat" || raw == "turn_limit" ||
        raw == "aborted" || raw == "unknown") {
        return raw;
    }
    return "unknown";
}

RecordedUnitSnapshot snapshotUnit(const UnitState& u) {
    RecordedUnitSnapshot s;
    s.side = u.side;
    s.slotIndex = u.slotIndex;
    s.characterId = u.characterId;
    s.name = u.name;
    s.attribute = attributeToString(u.attribute);
    s.isBackup = u.isBackup;
    s.alive = u.isAlive();
    s.hpRatio = u.hpRatio;
    s.hpCurrent = u.hpCurrent;
    s.hpMax = u.hpMax;
    s.atkTotal = u.atkTotal;
    s.defTotal = u.defTotal;
    s.weakCurrent = u.weakCurrent;
    s.weakMax = u.weakMax;
    return s;
}

const UnitState* matchUnit(const std::vector<UnitState>& units, int slotIndex, int characterId) noexcept {
    for (const auto& u : units) {
        if (slotIndex >= 0 && u.slotIndex == slotIndex) {
            return &u;
        }
    }
    if (characterId > 0) {
        for (const auto& u : units) {
            if (u.characterId == characterId) {
                return &u;
            }
        }
    }
    return nullptr;
}

int countLivingUnits(const std::vector<UnitState>& units) noexcept {
    int count = 0;
    for (const auto& u : units) {
        if (u.isAlive() && !u.isBackup) {
            ++count;
        }
    }
    return count;
}

nlohmann::json optIntToJson(const std::optional<int>& v) {
    return v.has_value() ? nlohmann::json(*v) : nlohmann::json(nullptr);
}

nlohmann::json optDoubleToJson(const std::optional<double>& v) {
    return v.has_value() ? nlohmann::json(*v) : nlohmann::json(nullptr);
}

nlohmann::json unitSnapshotToJson(const RecordedUnitSnapshot& u) {
    return nlohmann::json{
        {"side", toString(u.side)},
        {"slot_index", u.slotIndex},
        {"character_id", u.characterId},
        {"name", u.name},
        {"attribute", u.attribute},
        {"is_backup", u.isBackup},
        {"alive", u.alive},
        {"hp_ratio", u.hpRatio},
        {"hp_current", optIntToJson(u.hpCurrent)},
        {"hp_max", optIntToJson(u.hpMax)},
        {"atk_total", optIntToJson(u.atkTotal)},
        {"def_total", optIntToJson(u.defTotal)},
        {"weak_current", u.weakCurrent},
        {"weak_max", u.weakMax}
    };
}

} // namespace

std::string CombatRecorder::sanitizeFilenameToken(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.front() == '_') {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    if (out.empty()) {
        return "default";
    }
    if (out.size() > 48) {
        out.resize(48);
    }
    return out;
}

void CombatRecorder::beginSession(const BattleState& initialState,
                                  const std::string& modeId,
                                  BattleObjective objective,
                                  int combatWeightsVersion,
                                  const std::string& stageLabel,
                                  const std::string& source) {
    session_ = CombatSessionRecord{};
    session_.schemaVersion = 1;

    const std::string cleanMode = sanitizeFilenameToken(modeId.empty() ? initialState.modeId : modeId);
    const std::uint32_t seq = (gSessionSeq.fetch_add(1, std::memory_order_relaxed) + 1U) & 0xFFFFU;
    std::ostringstream idStream;
    idStream << nowFileTimestamp() << "_" << cleanMode << "_"
             << std::hex << std::setw(4) << std::setfill('0') << seq;
    session_.sessionId = idStream.str();

    session_.startedAtIso = nowIsoTimestamp();
    session_.modeId = modeId.empty() ? initialState.modeId : modeId;
    session_.stageLabel = stageLabel;
    session_.objective = toString(objective);
    session_.source = source.empty() ? "live" : source;
    session_.combatWeightsVersion = combatWeightsVersion;

    session_.initialAllies.reserve(initialState.allies.size());
    for (const auto& a : initialState.allies) {
        session_.initialAllies.push_back(snapshotUnit(a));
    }
    session_.initialEnemies.reserve(initialState.enemies.size());
    for (const auto& e : initialState.enemies) {
        session_.initialEnemies.push_back(snapshotUnit(e));
    }

    startClock_ = std::chrono::steady_clock::now();
    active_ = true;
    finished_ = false;
}

void CombatRecorder::recordTurnPlan(const BattleState& stateBefore,
                                    const PlannedTurn& plan,
                                    const BattleState& predictedStateAfterTurn,
                                    const BattleSimulator* sim) {
    if (!active_) {
        return;
    }

    if (session_.turns.empty() && plan.monteCarlo.rollouts > 0) {
        session_.initialPrediction = plan.monteCarlo;
    }

    RecordedTurn turn;
    turn.turnNumber = (stateBefore.turnNumber > 0) ? stateBefore.turnNumber : (static_cast<int>(session_.turns.size()) + 1);
    turn.waveCurrent = stateBefore.waveCurrent;
    turn.waveTotal = stateBefore.waveTotal;
    turn.actionSlotsAvailable = stateBefore.remainingActionSlots();
    turn.predictedWinRate = plan.monteCarlo.winRate;
    turn.heuristicScore = plan.heuristicScore;
    turn.predictedTurnDamage = plan.expectedTurnDamage;
    turn.predictedBestSingleHit = plan.bestSingleHit;
    turn.predictedKills = plan.expectedKills;
    turn.predictedMerges = plan.expectedMerges;
    turn.triggersPowerBurst = plan.triggersPowerBurst;
    turn.triggersWeakStun = plan.triggersWeakStun;
    turn.planElapsedMs = plan.elapsedMs;
    turn.mcElapsedMs = plan.monteCarlo.elapsedMs;

    BattleState preview = stateBefore;
    turn.plannedActions.reserve(plan.actions.size());
    for (const auto& act : plan.actions) {
        RecordedAction ra;
        ra.type = actionTypeToString(act.type);
        ra.cardSlot = act.cardSlot;
        ra.targetSlot = act.targetSlot;
        ra.moveToSlot = act.moveToSlot;
        if (act.cardSlot >= 0 && act.cardSlot < 7 &&
            preview.hand[static_cast<std::size_t>(act.cardSlot)].occupied) {
            const auto& card = preview.hand[static_cast<std::size_t>(act.cardSlot)];
            ra.ownerCharacterId = card.ownerCharacterId;
            ra.starRank = card.starRank;
            ra.isEnergyCard = card.isEnergyCard;
        }
        ra.label = CombatPlanner::formatAction(act, preview);
        turn.plannedActions.push_back(std::move(ra));

        if (sim != nullptr) {
            sim->step(preview, act, nullptr);
        }
    }

    auto appendDeltas = [&](const std::vector<UnitState>& beforeUnits,
                            const std::vector<UnitState>& predUnits,
                            double& dropSum) {
        for (const auto& uBefore : beforeUnits) {
            if (uBefore.isBackup) {
                continue;
            }
            const UnitState* uPred = matchUnit(predUnits, uBefore.slotIndex, uBefore.characterId);
            RecordedUnitDelta delta;
            delta.side = uBefore.side;
            delta.slotIndex = uBefore.slotIndex;
            delta.characterId = uBefore.characterId;
            delta.hpRatioBefore = uBefore.isAlive() ? std::clamp(uBefore.hpRatio, 0.0, 1.0) : 0.0;
            delta.hpCurrentBefore = uBefore.hpCurrent;
            if (uPred != nullptr) {
                delta.hpRatioPredicted = uPred->isAlive() ? std::clamp(uPred->hpRatio, 0.0, 1.0) : 0.0;
                delta.hpCurrentPredicted = uPred->hpCurrent;
            } else {
                delta.hpRatioPredicted = delta.hpRatioBefore;
                delta.hpCurrentPredicted = delta.hpCurrentBefore;
            }
            delta.predictedHpDropRatio = std::max(0.0, delta.hpRatioBefore - delta.hpRatioPredicted);
            dropSum += delta.predictedHpDropRatio;
            turn.unitDeltas.push_back(std::move(delta));
        }
    };

    appendDeltas(stateBefore.allies, predictedStateAfterTurn.allies, turn.predictedAllyHpDropSum);
    appendDeltas(stateBefore.enemies, predictedStateAfterTurn.enemies, turn.predictedEnemyHpDropSum);

    session_.turns.push_back(std::move(turn));
}

bool CombatRecorder::recordTurnActual(int turnNumber, const BattleState& actualStateAfterTurn) {
    if (!active_) {
        return false;
    }
    RecordedTurn* targetTurn = nullptr;
    for (auto& t : session_.turns) {
        if (t.turnNumber == turnNumber) {
            targetTurn = &t;
            break;
        }
    }
    if (targetTurn == nullptr) {
        return false;
    }

    double actualAllyDrop = 0.0;
    double actualEnemyDrop = 0.0;
    for (auto& delta : targetTurn->unitDeltas) {
        const auto& pool = (delta.side == TeamSide::Ally)
                               ? actualStateAfterTurn.allies
                               : actualStateAfterTurn.enemies;
        const UnitState* uAct = matchUnit(pool, delta.slotIndex, delta.characterId);
        if (uAct == nullptr) {
            continue;
        }
        const double ratioAct = uAct->isAlive() ? std::clamp(uAct->hpRatio, 0.0, 1.0) : 0.0;
        delta.hpRatioActual = ratioAct;
        delta.hpCurrentActual = uAct->hpCurrent;
        const double drop = std::max(0.0, delta.hpRatioBefore - ratioAct);
        delta.actualHpDropRatio = drop;
        if (delta.side == TeamSide::Ally) {
            actualAllyDrop += drop;
        } else {
            actualEnemyDrop += drop;
        }
    }

    targetTurn->hasActualObservation = true;
    targetTurn->actualAllyHpDropSum = actualAllyDrop;
    targetTurn->actualEnemyHpDropSum = actualEnemyDrop;
    return true;
}

void CombatRecorder::finishSession(const std::string& outcome,
                                   const BattleState* finalState,
                                   const std::string& notes) {
    if (!active_) {
        return;
    }
    session_.outcome = normalizeOutcome(outcome);
    session_.finishedAtIso = nowIsoTimestamp();
    session_.totalTurns = static_cast<int>(session_.turns.size());
    session_.notes = notes;
    const auto nowClock = std::chrono::steady_clock::now();
    session_.durationMs = std::chrono::duration<double, std::milli>(nowClock - startClock_).count();

    if (finalState != nullptr) {
        session_.finalAlliesAlive = countLivingUnits(finalState->allies);
        session_.finalEnemiesAlive = countLivingUnits(finalState->enemies);
    }
    finished_ = true;
}

std::optional<std::filesystem::path> CombatRecorder::saveToDir(
    const std::filesystem::path& outputDir) const {
    if (!active_ || session_.sessionId.empty()) {
        return std::nullopt;
    }

    std::error_code ec;
    std::filesystem::create_directories(outputDir, ec);
    if (ec) {
        return std::nullopt;
    }

    nlohmann::json j;
    j["schema_version"] = session_.schemaVersion;
    j["session_id"] = session_.sessionId;
    j["started_at"] = session_.startedAtIso;
    j["finished_at"] = session_.finishedAtIso;
    j["mode_id"] = session_.modeId;
    j["stage_label"] = session_.stageLabel;
    j["objective"] = session_.objective;
    j["source"] = session_.source;
    j["combat_weights_version"] = session_.combatWeightsVersion;
    j["outcome"] = session_.outcome;
    j["total_turns"] = session_.totalTurns;
    j["final_allies_alive"] = session_.finalAlliesAlive;
    j["final_enemies_alive"] = session_.finalEnemiesAlive;
    j["duration_ms"] = session_.durationMs;
    j["notes"] = session_.notes;

    j["initial_prediction"] = nlohmann::json{
        {"rollouts", session_.initialPrediction.rollouts},
        {"wins", session_.initialPrediction.wins},
        {"losses", session_.initialPrediction.losses},
        {"turn_limits", session_.initialPrediction.turnLimits},
        {"win_rate", session_.initialPrediction.winRate},
        {"avg_turns_to_end", session_.initialPrediction.avgTurnsToEnd},
        {"avg_allies_alive", session_.initialPrediction.avgAlliesAlive},
        {"avg_total_damage", session_.initialPrediction.avgTotalDamage},
        {"avg_best_single_hit", session_.initialPrediction.avgBestSingleHit},
        {"elapsed_ms", session_.initialPrediction.elapsedMs}
    };

    nlohmann::json alliesJson = nlohmann::json::array();
    for (const auto& u : session_.initialAllies) {
        alliesJson.push_back(unitSnapshotToJson(u));
    }
    j["initial_allies"] = std::move(alliesJson);

    nlohmann::json enemiesJson = nlohmann::json::array();
    for (const auto& u : session_.initialEnemies) {
        enemiesJson.push_back(unitSnapshotToJson(u));
    }
    j["initial_enemies"] = std::move(enemiesJson);

    nlohmann::json turnsJson = nlohmann::json::array();
    for (const auto& t : session_.turns) {
        nlohmann::json actsJson = nlohmann::json::array();
        for (const auto& a : t.plannedActions) {
            actsJson.push_back(nlohmann::json{
                {"type", a.type},
                {"card_slot", a.cardSlot},
                {"target_slot", a.targetSlot},
                {"move_to_slot", a.moveToSlot},
                {"owner_character_id", a.ownerCharacterId},
                {"star_rank", a.starRank},
                {"is_energy_card", a.isEnergyCard},
                {"label", a.label}
            });
        }

        nlohmann::json deltasJson = nlohmann::json::array();
        for (const auto& d : t.unitDeltas) {
            deltasJson.push_back(nlohmann::json{
                {"side", toString(d.side)},
                {"slot_index", d.slotIndex},
                {"character_id", d.characterId},
                {"hp_ratio_before", d.hpRatioBefore},
                {"hp_ratio_predicted", d.hpRatioPredicted},
                {"hp_ratio_actual", optDoubleToJson(d.hpRatioActual)},
                {"hp_current_before", optIntToJson(d.hpCurrentBefore)},
                {"hp_current_predicted", optIntToJson(d.hpCurrentPredicted)},
                {"hp_current_actual", optIntToJson(d.hpCurrentActual)},
                {"predicted_hp_drop_ratio", d.predictedHpDropRatio},
                {"actual_hp_drop_ratio", optDoubleToJson(d.actualHpDropRatio)}
            });
        }

        turnsJson.push_back(nlohmann::json{
            {"turn_number", t.turnNumber},
            {"wave_current", t.waveCurrent},
            {"wave_total", t.waveTotal},
            {"action_slots_available", t.actionSlotsAvailable},
            {"predicted_win_rate", t.predictedWinRate},
            {"heuristic_score", t.heuristicScore},
            {"predicted_turn_damage", t.predictedTurnDamage},
            {"predicted_best_single_hit", t.predictedBestSingleHit},
            {"predicted_kills", t.predictedKills},
            {"predicted_merges", t.predictedMerges},
            {"triggers_power_burst", t.triggersPowerBurst},
            {"triggers_weak_stun", t.triggersWeakStun},
            {"plan_elapsed_ms", t.planElapsedMs},
            {"mc_elapsed_ms", t.mcElapsedMs},
            {"planned_actions", std::move(actsJson)},
            {"unit_deltas", std::move(deltasJson)},
            {"predicted_enemy_hp_drop_sum", t.predictedEnemyHpDropSum},
            {"predicted_ally_hp_drop_sum", t.predictedAllyHpDropSum},
            {"has_actual_observation", t.hasActualObservation},
            {"actual_enemy_hp_drop_sum", optDoubleToJson(t.actualEnemyHpDropSum)},
            {"actual_ally_hp_drop_sum", optDoubleToJson(t.actualAllyHpDropSum)}
        });
    }
    j["turns"] = std::move(turnsJson);

    const std::filesystem::path finalPath = outputDir / (session_.sessionId + ".json");
    const std::filesystem::path tmpPath = outputDir / (session_.sessionId + ".json.tmp");

    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return std::nullopt;
        }
        const std::string dumped = j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        ofs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
        ofs.put('\n');
        ofs.flush();
        if (!ofs.good()) {
            return std::nullopt;
        }
    }

    if (std::filesystem::exists(finalPath, ec)) {
        std::filesystem::remove(finalPath, ec);
    }
    std::filesystem::rename(tmpPath, finalPath, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return std::nullopt;
    }

    return finalPath;
}

} // namespace tgbot
