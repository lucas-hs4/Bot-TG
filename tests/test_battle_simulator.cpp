#include "tactical/BattleSimulator.hpp"
#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>

namespace {

int gSimFailures = 0;

void simCheck(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL][BattleSimulator] " << msg << '\n';
        ++gSimFailures;
    }
}

tgbot::UnitState makeUnit(tgbot::TeamSide side, int slot, int charId,
                          tgbot::AttributeId attr, int hp, int atk, int def) {
    tgbot::UnitState u;
    u.side = side;
    u.slotIndex = slot;
    u.characterId = charId;
    u.attribute = attr;
    u.alive = true;
    u.hpCurrent = hp;
    u.hpMax = hp;
    u.hpRatio = 1.0;
    u.atkTotal = atk;
    u.defTotal = def;
    u.weakMax = 4;
    return u;
}

tgbot::HandCard makeCard(int slot, int charId, int unitSlot, int stars, bool energy = false) {
    tgbot::HandCard c;
    c.slotIndex = slot;
    c.occupied = true;
    c.ownerCharacterId = energy ? 0 : charId;
    c.ownerUnitSlot = energy ? -1 : unitSlot;
    c.starRank = stars;
    c.isEnergyCard = energy;
    c.isUsable = true;
    return c;
}

tgbot::BattleState makeBasicState() {
    tgbot::BattleState st;
    st.modeId = "default";
    st.phase = tgbot::BattlePhase::Planning;
    st.turnNumber = 1;
    st.maxActionSlots = 4;
    st.usedActionSlots = 0;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 10000, 2000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 20000, 1500, 800));
    return st;
}

void testCombatWeightsAndModeMultipliers(const tgbot::KnowledgeBase& kb) {
    simCheck(kb.hasCombatWeightsFile(), "combat_weights.json deve ser carregado");
    const auto defMult = kb.combatWeights().getModeMultiplier("modo_inexistente_xyz");
    simCheck(std::abs(defMult.allyDmgMult - 1.0) < 1e-9, "modeId desconhecido deve cair para default (1.0)");

    // Cria uma copia do KB com mode_multipliers customizado nao e necessario:
    // testamos que o carregamento e validacao passaram com 0 erros
    const auto rep = kb.validate();
    simCheck(rep.ok(), "KnowledgeBase::validate() com combat_weights.json deve retornar ok()");
}

void testNaturalMergeVsMoveCard(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    // Mao: [9991 1*] [9992 1*] [9991 1*]
    st.hand[0] = makeCard(0, 9991, 0, 1);
    st.hand[1] = makeCard(1, 9992, 0, 1);
    st.hand[2] = makeCard(2, 9991, 0, 1);

    // generateLegalActions deve gerar MoveCard somente quando cria fusao
    const auto actions = sim.generateLegalActions(st);
    int moveCount = 0;
    for (const auto& a : actions) {
        if (a.type == tgbot::SimActionType::MoveCard) {
            ++moveCount;
            tgbot::BattleState probe = st;
            const auto probeRes = sim.step(probe, a);
            simCheck(probeRes.applied && probeRes.mergesTriggered > 0,
                     "Todo MoveCard gerado deve resultar imediatamente em fusao");
        }
    }
    simCheck(moveCount > 0, "Deve gerar pelo menos 1 MoveCard valido");

    // 1) Fusao natural gratis: jogar carta do meio (slot 1) -> 9991 1* + 9991 1* fundem para 2* gastando apenas 1 slot
    tgbot::BattleState stNatural = st;
    const auto resNat = sim.step(stNatural, {tgbot::SimActionType::PlayCard, 1, 0, -1});
    simCheck(resNat.applied && resNat.mergesTriggered == 1, "Fusao natural deve ocorrer ao jogar carta do meio");
    simCheck(stNatural.usedActionSlots == 1, "Fusao natural nao deve gastar slot extra");
    simCheck(!stNatural.hand[0].occupied && stNatural.hand[6].occupied && stNatural.hand[6].starRank == 2,
             "Carta fundida deve virar 2* compactada a direita (slot 6)");

    // 2) MoveCard gasta 1 slot e funde
    tgbot::BattleState stMove = st;
    const auto resMove = sim.step(stMove, {tgbot::SimActionType::MoveCard, 0, -1, 1});
    simCheck(resMove.applied && resMove.mergesTriggered == 1, "MoveCard deve fundir cartas adjacentes");
    simCheck(stMove.usedActionSlots == 1, "MoveCard deve gastar 1 slot de acao");
}

void testPowerBurstAndEnergyCardExclusion(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);

    // 1) Fusao natural 2*+2*->3* de personagem ativa PowerBurst e universalWeak em todas as cartas dele
    tgbot::BattleState st = makeBasicState();
    st.hand[0] = makeCard(0, 9991, 0, 2);
    st.hand[1] = makeCard(1, 9992, 0, 1);
    st.hand[2] = makeCard(2, 9991, 0, 2);
    st.hand[3] = makeCard(3, 9991, 0, 1);

    const auto resMerge = sim.step(st, {tgbot::SimActionType::PlayCard, 1, 0, -1});
    simCheck(resMerge.powerBurstTriggered, "Fusao 2*+2*->3* de personagem deve ativar PowerBurst");
    simCheck(st.allies[0].universalWeakActive, "Personagem deve ganhar universalWeakActive");
    simCheck(st.hand[5].occupied && st.hand[5].starRank == 3 && st.hand[5].hasUniversalWeak,
             "Carta 3* compactada em slot 5 deve ter hasUniversalWeak");
    simCheck(st.hand[6].occupied && st.hand[6].ownerCharacterId == 9991 && st.hand[6].hasUniversalWeak,
             "Demais cartas do mesmo personagem (slot 6) devem ganhar hasUniversalWeak");

    // Consome universalWeak apenas na 1a carta jogada (mesmo sem vantagem elemental: STR vs SPD)
    const int weakBefore = st.enemies[0].weakCurrent;
    const auto resUse = sim.step(st, {tgbot::SimActionType::PlayCard, 5, 0, -1});
    simCheck(resUse.applied, "1a carta apos PowerBurst deve ser aplicada");
    simCheck(st.enemies[0].weakCurrent == weakBefore + 1, "universalWeak deve aplicar +1 Weak mesmo sem vantagem");
    simCheck(!st.allies[0].universalWeakActive, "universalWeakActive deve ser consumido na 1a carta");
    simCheck(st.hand[6].occupied && !st.hand[6].hasUniversalWeak,
             "hasUniversalWeak deve ser limpo das demais cartas apos uso");

    // 2) Fusao 2*+2*->3* de isEnergyCard NUNCA ativa PowerBurst
    tgbot::BattleState stEnergy = makeBasicState();
    stEnergy.hand[0] = makeCard(0, 0, -1, 2, true);
    stEnergy.hand[1] = makeCard(1, 9992, 0, 1, false);
    stEnergy.hand[2] = makeCard(2, 0, -1, 2, true);
    const auto resEnergyMerge = sim.step(stEnergy, {tgbot::SimActionType::PlayCard, 1, 0, -1});
    simCheck(resEnergyMerge.mergesTriggered == 1, "Cartas de energia 2*+2* devem fundir para 3*");
    simCheck(!resEnergyMerge.powerBurstTriggered, "Fusao 2*+2*->3* de Carta de Energia NUNCA ativa PowerBurst");
    simCheck(!stEnergy.allies[0].universalWeakActive, "Carta de Energia nao pode ativar universalWeak");
}

void testRankUpDoesNotTriggerPowerBurst(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    st.hand[0] = makeCard(0, 9991, 0, 2);

    sim.applyRankUpToCard(st, 0, 1);
    simCheck(st.hand[0].starRank == 3, "Rank-Up deve elevar 2* para 3*");
    simCheck(!st.hand[0].isPowerBurst, "Rank-Up NAO pode marcar isPowerBurst");
    simCheck(!st.hand[0].hasUniversalWeak, "Rank-Up NAO pode ativar hasUniversalWeak");
    simCheck(!st.allies[0].universalWeakActive, "Rank-Up NAO pode ativar universalWeakActive no aliado");
}

void testBlockStacksReduction(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    st.enemies[0].blockStacks = 2;
    st.hand[0] = makeCard(0, 9991, 0, 1);
    st.hand[1] = makeCard(1, 9992, 0, 1);
    st.hand[2] = makeCard(2, 9993, 0, 1);

    const auto r1 = sim.step(st, {tgbot::SimActionType::PlayCard, 0, 0, -1});
    const auto r2 = sim.step(st, {tgbot::SimActionType::PlayCard, 5, 0, -1});
    const auto r3 = sim.step(st, {tgbot::SimActionType::PlayCard, 6, 0, -1});

    simCheck(r1.blocksBroken == 1 && r2.blocksBroken == 1 && r3.blocksBroken == 0,
             "blockStacks=2 deve quebrar exatamente nos 2 primeiros hits");
    simCheck(st.enemies[0].blockStacks == 0, "blockStacks deve zerar apos 2 hits");
    simCheck(r3.totalDamage > r1.totalDamage * 4.0, "3o hit sem Block deve causar dano muito maior que hits bloqueados");
}

void testShieldBreakAndTurnEndWeakCleanse(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);

    // 1) Escudo absorvendo dano + quebra de escudo
    tgbot::BattleState st = makeBasicState();
    st.allies[0].hasSmashPotential = true;
    st.enemies[0].shieldHp = 300.0;
    st.hand[0] = makeCard(0, 9991, 0, 1);
    const auto rBreak = sim.step(st, {tgbot::SimActionType::PlayCard, 0, 0, -1});
    simCheck(rBreak.shieldsBroken == 1, "Escudo pequeno deve ser quebrado pelo ataque");
    simCheck(st.enemies[0].shieldHp == 0.0, "shieldHp deve zerar apos quebra");

    // 2) Escudo sobrevivendo ao fim do turno reduz weakCurrent via onTurnEndWithShield
    tgbot::BattleState stCleanse = makeBasicState();
    stCleanse.allies[0].shieldHp = 2000.0;
    stCleanse.allies[0].cleansesWeakWithShield = true;
    stCleanse.allies[0].weakCurrent = 3;
    sim.startNextPlayerTurn(stCleanse);
    simCheck(stCleanse.allies[0].weakCurrent == 2,
             "onTurnEndWithShield deve reduzir weakCurrent em 1 quando escudo sobrevive");
}

void testProvokeRestrictsTargets(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 1, 8882, tgbot::AttributeId::Skill, 20000, 1200, 600));
    st.enemies[1].isProvoking = true;
    st.enemies[1].provokeTurns = 2;
    st.hand[0] = makeCard(0, 9991, 0, 1);

    const auto actions = sim.generateLegalActions(st);
    simCheck(actions.size() == 1 && actions[0].targetSlot == 1,
             "Provoke deve restringir generateLegalActions apenas ao provocador vivo (slot 1)");
}

void testLethalBlocksHealAndDispelClears(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    st.allies[0].hpCurrent = 5000;
    st.allies[0].hpRatio = 0.5;
    st.allies[0].isLethal = true;
    st.allies[0].lethalTurns = 2;
    st.allies[0].isStunned = true;
    st.allies[0].stunTurns = 1;

    // 1) Com Lethal ativo, cura deve ser 0 e PV inalterado
    tgbot::SimStepResult rBlocked;
    sim.applyHealingToUnit(st.allies[0], 2000.0, rBlocked);
    simCheck(rBlocked.totalHealing == 0.0, "Lethal deve zerar totalHealing");
    simCheck(*st.allies[0].hpCurrent == 5000, "Lethal deve manter PV inalterado");

    // 2) Dispel limpa Lethal e Stun, e cura volta a funcionar normalmente
    sim.applyDispelToUnit(st.allies[0]);
    simCheck(!st.allies[0].isLethal && !st.allies[0].isStunned, "Dispel deve limpar Lethal e Stun");
    tgbot::SimStepResult rHealed;
    sim.applyHealingToUnit(st.allies[0], 2000.0, rHealed);
    simCheck(rHealed.totalHealing == 2000.0 && *st.allies[0].hpCurrent == 7000,
             "Apos Dispel, cura deve recuperar PV normalmente");
}

void testHolesInHandStunnedAllyTurnLimitAndBuffDecay(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);

    // 1) Mao com buracos (slots 0 e 2 vazios, cartas em 1, 3, 5)
    tgbot::BattleState stHoles = makeBasicState();
    stHoles.hand[1] = makeCard(1, 9991, 0, 1);
    stHoles.hand[3] = makeCard(3, 9992, 0, 1);
    stHoles.hand[5] = makeCard(5, 9991, 0, 1);
    const auto holeActions = sim.generateLegalActions(stHoles);
    int holeMoves = 0;
    for (const auto& a : holeActions) {
        if (a.type == tgbot::SimActionType::MoveCard) {
            ++holeMoves;
            tgbot::BattleState probe = stHoles;
            const auto res = sim.step(probe, a);
            simCheck(res.applied && res.mergesTriggered > 0,
                     "MoveCard em mao com buracos deve aplicar e fundir corretamente");
        }
    }
    simCheck(holeMoves > 0, "Mao com buracos deve gerar MoveCard validos");

    // 2) Aliado stunned nao gera PlayCard nem consegue jogar em step()
    tgbot::BattleState stStun = makeBasicState();
    stStun.allies[0].isStunned = true;
    stStun.allies[0].stunTurns = 1;
    stStun.hand[0] = makeCard(0, 9991, 0, 1);
    const auto stunActions = sim.generateLegalActions(stStun);
    simCheck(stunActions.empty(), "Aliado stunned nao deve gerar PlayCard para suas cartas");
    const auto stunStep = sim.step(stStun, {tgbot::SimActionType::PlayCard, 0, 0, -1});
    simCheck(!stunStep.applied, "Aliado stunned nao pode jogar carta em step()");

    // 3) BattleOutcome::TurnLimitReached
    tgbot::BattleState stLimit = makeBasicState();
    stLimit.maxTurns = 6;
    stLimit.turnNumber = 7;
    simCheck(sim.evaluateOutcome(stLimit) == tgbot::BattleOutcome::TurnLimitReached,
             "turnNumber > maxTurns deve retornar TurnLimitReached");

    // 4) Expiracao de atkBuffPct apos atkBuffTurns em startNextPlayerTurn
    tgbot::BattleState stDecay = makeBasicState();
    stDecay.allies[0].atkBuffPct = 25.0;
    stDecay.allies[0].atkBuffTurns = 2;
    sim.startNextPlayerTurn(stDecay);
    simCheck(stDecay.allies[0].atkBuffTurns == 1 && stDecay.allies[0].atkBuffPct == 25.0,
             "atkBuffPct deve permanecer ativo enquanto atkBuffTurns > 0");
    sim.startNextPlayerTurn(stDecay);
    simCheck(stDecay.allies[0].atkBuffTurns == 0 && stDecay.allies[0].atkBuffPct == 0.0,
             "atkBuffPct deve zerar quando atkBuffTurns chega a 0");
}

void testOrderMattersVulnerableBeforeDps(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);

    // Cenario A: inimigo ja com Vulnerable antes do ataque
    tgbot::BattleState stA = makeBasicState();
    stA.enemies[0].vulnerableTurns = 2;
    stA.enemies[0].vulnerablePct = 30.0;
    stA.hand[0] = makeCard(0, 9991, 0, 2);
    const auto rA = sim.step(stA, {tgbot::SimActionType::PlayCard, 0, 0, -1});

    // Cenario B: inimigo sem Vulnerable
    tgbot::BattleState stB = makeBasicState();
    stB.hand[0] = makeCard(0, 9991, 0, 2);
    const auto rB = sim.step(stB, {tgbot::SimActionType::PlayCard, 0, 0, -1});

    simCheck(rA.totalDamage > rB.totalDamage * 1.25,
             "Ataque com Vulnerable ativo deve causar ~30% mais dano que sem Vulnerable");
}

void testWeakStunEnergySupremeDeterminismAndParsedSkill(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);

    // 1) Weak enchendo ate weakMax -> Stun -> inimigo pula acao em simulateEnemyTurn
    tgbot::BattleState st = makeBasicState();
    // Ally Strength vence Enemy Skill (1.2x -> aplica Weak)
    st.enemies[0].attribute = tgbot::AttributeId::Skill;
    st.enemies[0].weakMax = 2;
    st.enemies[0].weakCurrent = 1;
    st.hand[0] = makeCard(0, 9991, 0, 1);

    const auto rWeak = sim.step(st, {tgbot::SimActionType::PlayCard, 0, 0, -1});
    simCheck(rWeak.weakStunTriggered, "Atingir weakMax deve disparar weakStunTriggered");
    simCheck(st.enemies[0].isStunned, "Inimigo deve ficar stunned");

    const int allyHpBefore = *st.allies[0].hpCurrent;
    sim.simulateEnemyTurn(st);
    simCheck(*st.allies[0].hpCurrent == allyHpBefore, "Inimigo stunned deve pular acao em simulateEnemyTurn");

    // 2) Carta de Energia (1*/2*/3*) + UseSupremeSkill
    tgbot::BattleState stSup = makeBasicState();
    stSup.supremeSkillId = "kagune_strike";
    stSup.hand[0] = makeCard(0, 0, -1, 2, true); // +50%
    stSup.hand[1] = makeCard(1, 0, -1, 2, true); // +50% -> 100%
    sim.step(stSup, {tgbot::SimActionType::PlayCard, 0, -1, -1});
    simCheck(std::abs(stSup.supremeGaugeRatio - 0.50) < 1e-6, "Carta de energia 2* deve dar +50%");
    sim.step(stSup, {tgbot::SimActionType::PlayCard, 6, -1, -1});
    simCheck(stSup.supremeSkillReady, "Duas cartas de energia 2* devem deixar Suprema pronta (100%)");

    const auto rSup = sim.step(stSup, {tgbot::SimActionType::UseSupremeSkill, -1, 0, -1});
    simCheck(rSup.applied && rSup.totalDamage > 0.0, "UseSupremeSkill deve aplicar dano");
    simCheck(stSup.supremeUsedThisTurn && stSup.supremeGaugeRatio == 0.0,
             "UseSupremeSkill deve zerar gauge e marcar supremeUsedThisTurn");

    // 3) Determinismo (rng == nullptr) vs seed fixa
    tgbot::BattleState stDet1 = makeBasicState();
    tgbot::BattleState stDet2 = makeBasicState();
    stDet1.hand[0] = makeCard(0, 1001, 0, 1); // Rize (presente em skills_parsed.json)
    stDet2.hand[0] = makeCard(0, 1001, 0, 1);
    stDet1.allies[0].characterId = 1001;
    stDet2.allies[0].characterId = 1001;

    const auto d1 = sim.step(stDet1, {tgbot::SimActionType::PlayCard, 0, 0, -1}, nullptr);
    const auto d2 = sim.step(stDet2, {tgbot::SimActionType::PlayCard, 0, 0, -1}, nullptr);
    simCheck(std::abs(d1.totalDamage - d2.totalDamage) < 1e-9, "Modo deterministico deve ser 100% identico");
    simCheck(stDet1.allies[0].atkBuffPct > 0.0, "Integracao com skills_parsed.json (Rize 1001) deve aplicar boost");

    std::mt19937 rng1(42);
    std::mt19937 rng2(42);
    tgbot::BattleState stRng1 = makeBasicState();
    tgbot::BattleState stRng2 = makeBasicState();
    stRng1.hand[0] = makeCard(0, 1001, 0, 1);
    stRng2.hand[0] = makeCard(0, 1001, 0, 1);
    const auto rRng1 = sim.step(stRng1, {tgbot::SimActionType::PlayCard, 0, 0, -1}, &rng1);
    const auto rRng2 = sim.step(stRng2, {tgbot::SimActionType::PlayCard, 0, 0, -1}, &rng2);
    simCheck(std::abs(rRng1.totalDamage - rRng2.totalDamage) < 1e-9, "Seed fixa deve produzir resultado identico");
}

void testRightCompactionPlayMiddleFromFullHand(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    // Mao cheia 0..6 com IDs distintos para nao disparar fusao
    for (int i = 0; i < 7; ++i) {
        st.hand[static_cast<std::size_t>(i)] = makeCard(i, 9991 + i, 0, 1);
    }

    // Joga carta do meio (slot 4: char 9995)
    const auto res = sim.step(st, {tgbot::SimActionType::PlayCard, 4, 0, -1});
    simCheck(res.applied, "Jogar slot 4 de mao cheia deve aplicar");
    simCheck(!st.hand[0].occupied, "Apos jogar slot 4, apenas slot 0 deve ficar vazio");

    // Slots 0..3 deslocam para 1..4; slots 5..6 permanecem fixos em 5..6
    const int expectedIds[6] = {9991, 9992, 9993, 9994, 9996, 9997};
    for (int i = 0; i < 6; ++i) {
        const std::size_t slot = static_cast<std::size_t>(i + 1);
        simCheck(st.hand[slot].occupied &&
                     st.hand[slot].ownerCharacterId == expectedIds[i] &&
                     st.hand[slot].slotIndex == static_cast<int>(slot),
                 "Compactacao a direita deve alinhar slot " + std::to_string(slot) + " corretamente");
    }
}

void testRightCompactionCascadeMerge(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleSimulator sim(kb);
    tgbot::BattleState st = makeBasicState();
    // [0:9991 2*] [1:9991 1*] [2:9992 1*] [3:9991 1*]
    st.hand[0] = makeCard(0, 9991, 0, 2);
    st.hand[1] = makeCard(1, 9991, 0, 1);
    st.hand[2] = makeCard(2, 9992, 0, 1);
    st.hand[3] = makeCard(3, 9991, 0, 1);

    // Joga slot 2 (9992): 9991 1*+1*->2* e cascata 9991 2*+2*->3* (Power Burst)
    const auto res = sim.step(st, {tgbot::SimActionType::PlayCard, 2, 0, -1});
    simCheck(res.applied && res.mergesTriggered == 2,
             "Jogar carta entre iguais deve disparar fusao em cascata (2 merges)");
    simCheck(res.powerBurstTriggered, "Cascata 1*+1*->2* + 2*->3* deve disparar Power Burst");
    for (std::size_t i = 0; i < 6; ++i) {
        simCheck(!st.hand[i].occupied, "Slots 0..5 devem ficar vazios apos cascata compactada a direita");
    }
    simCheck(st.hand[6].occupied && st.hand[6].ownerCharacterId == 9991 &&
                 st.hand[6].starRank == 3 && st.hand[6].hasUniversalWeak,
             "Carta resultante 3* deve ficar alinhada a direita no slot 6 com universalWeak");
}

} // namespace

int runBattleSimulatorTests() {
    gSimFailures = 0;

    tgbot::KnowledgeBase kb;
    const bool loaded = kb.loadFromDir("config/knowledge");
    simCheck(loaded, "KnowledgeBase deve carregar config/knowledge");
    if (!loaded) {
        return 1;
    }

    testCombatWeightsAndModeMultipliers(kb);
    testNaturalMergeVsMoveCard(kb);
    testPowerBurstAndEnergyCardExclusion(kb);
    testRankUpDoesNotTriggerPowerBurst(kb);
    testBlockStacksReduction(kb);
    testShieldBreakAndTurnEndWeakCleanse(kb);
    testProvokeRestrictsTargets(kb);
    testLethalBlocksHealAndDispelClears(kb);
    testHolesInHandStunnedAllyTurnLimitAndBuffDecay(kb);
    testOrderMattersVulnerableBeforeDps(kb);
    testWeakStunEnergySupremeDeterminismAndParsedSkill(kb);
    testRightCompactionPlayMiddleFromFullHand(kb);
    testRightCompactionCascadeMerge(kb);

    if (gSimFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de BattleSimulator passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests (BattleSimulator): " << gSimFailures << " falha(s).\n";
    return 1;
}
