#include "tactical/GameState.hpp"
#include "tactical/TacticalGeometry.hpp"

#include <iostream>
#include <string>

namespace {

int gTacFailures = 0;

void tacCheck(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL][TacticalGeometry] " << msg << '\n';
        ++gTacFailures;
    }
}

void testCardTapBoxes() {
    int prevX = -1;
    for (int slot = 0; slot < 7; ++slot) {
        const auto box = tgbot::TacticalGeometry::computeCardTapBox(slot);
        tacCheck(box.valid(), "Card box deve ser valida para slot " + std::to_string(slot));
        tacCheck(box.x >= 0 && box.y >= 0 &&
                 box.x + box.w <= tgbot::TacticalGeometry::kScreenW &&
                 box.y + box.h <= tgbot::TacticalGeometry::kScreenH,
                 "Card box deve ficar dentro de 1280x720");
        tacCheck(box.x > prevX, "Card box X deve ser estritamente crescente");
        prevX = box.x;
    }
    tacCheck(!tgbot::TacticalGeometry::computeCardTapBox(-1).valid(), "Slot -1 deve ser invalido");
    tacCheck(!tgbot::TacticalGeometry::computeCardTapBox(7).valid(), "Slot 7 deve ser invalido");
}

void testEnemyTapBoxesNeverInvadeHand() {
    // Inimigo alto
    tgbot::UnitState highEnemy;
    highEnemy.screenBarX = 820;
    highEnemy.screenBarY = 180;
    highEnemy.screenBarW = 87;
    highEnemy.screenBarH = 10;
    const auto highBox = tgbot::TacticalGeometry::computeEnemyTapBox(highEnemy);
    tacCheck(highBox.valid(), "Inimigo alto deve ter box valida");
    tacCheck(highBox.y + highBox.h <= 520, "Inimigo alto deve ficar acima de y=520");

    // Inimigo baixo perto da mao de cartas
    tgbot::UnitState lowEnemy;
    lowEnemy.screenBarX = 760;
    lowEnemy.screenBarY = 490;
    lowEnemy.screenBarW = 87;
    lowEnemy.screenBarH = 10;
    const auto lowBox = tgbot::TacticalGeometry::computeEnemyTapBox(lowEnemy);
    tacCheck(lowBox.valid(), "Inimigo baixo deve ter box valida");
    tacCheck(lowBox.y + lowBox.h <= 520,
             "Inimigo baixo NUNCA pode invadir as cartas da mao (y+h <= 520)");

    // Inimigo sem barra valida
    tgbot::UnitState invalidEnemy;
    invalidEnemy.screenBarW = 0;
    tacCheck(!tgbot::TacticalGeometry::computeEnemyTapBox(invalidEnemy).valid(),
             "Inimigo sem barra valida deve retornar box invalida");
}

void testSupremeOrbAndMoveCardGesture() {
    const auto orb = tgbot::TacticalGeometry::computeSupremeOrbTapBox();
    tacCheck(orb.valid() && orb.x >= 0 && orb.y >= 0 &&
             orb.x + orb.w <= tgbot::TacticalGeometry::kScreenW &&
             orb.y + orb.h <= tgbot::TacticalGeometry::kScreenH,
             "Orbe da Suprema deve ter box valida dentro de 1280x720");

    const auto [fromBox, toBox] = tgbot::TacticalGeometry::computeMoveCardGesture(0, 2);
    tacCheck(fromBox.valid() && toBox.valid() && fromBox.centerX() < toBox.centerX(),
             "MoveCard(0 -> 2) deve gerar boxes validas da esquerda para a direita");

    const auto [badFrom, badTo] = tgbot::TacticalGeometry::computeMoveCardGesture(0, 0);
    tacCheck(!badFrom.valid() && !badTo.valid(), "MoveCard(0 -> 0) deve ser invalido");
}

} // namespace

int runTacticalCombatHandlerTests() {
    gTacFailures = 0;
    testCardTapBoxes();
    testEnemyTapBoxesNeverInvadeHand();
    testSupremeOrbAndMoveCardGesture();

    if (gTacFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de TacticalCombatHandler/Geometry passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests (TacticalCombatHandler): " << gTacFailures << " falha(s).\n";
    return 1;
}
