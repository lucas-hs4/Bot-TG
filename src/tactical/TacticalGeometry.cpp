#include "tactical/TacticalGeometry.hpp"

#include <algorithm>

namespace tgbot {

ScreenBox TacticalGeometry::computeCardTapBox(int cardSlot) noexcept {
    if (cardSlot < 0 || cardSlot >= static_cast<int>(kCardX.size())) {
        return ScreenBox{};
    }
    constexpr int kMargin = 12;
    ScreenBox b;
    b.x = kCardX[static_cast<std::size_t>(cardSlot)] + kMargin;
    b.y = kCardY + kMargin;
    b.w = kCardW - 2 * kMargin;
    b.h = kCardH - 2 * kMargin;
    return b;
}

ScreenBox TacticalGeometry::computeEnemyTapBox(const UnitState& enemy) noexcept {
    if (enemy.screenBarW <= 0 || enemy.screenBarH <= 0) {
        return ScreenBox{};
    }
    constexpr int kMaxAllowedBottom = kCardY - 12; // 520: NUNCA invade a mao de cartas (y >= 532)
    constexpr int kBoxW = 44;
    constexpr int kBoxH = 52;

    const int cx = enemy.screenBarX + enemy.screenBarW / 2;
    const int desiredTop = enemy.screenBarY + kTrunkOffsetY - kBoxH / 2;

    const int clampedX = std::clamp(cx - kBoxW / 2, 10, kScreenW - kBoxW - 10);
    const int clampedY = std::clamp(desiredTop, 20, kMaxAllowedBottom - kBoxH);
    return ScreenBox{clampedX, clampedY, kBoxW, kBoxH};
}

ScreenBox TacticalGeometry::computeSupremeOrbTapBox() noexcept {
    constexpr int kMargin = 16;
    return ScreenBox{
        kSupremeOrbX + kMargin,
        kSupremeOrbY + kMargin,
        kSupremeOrbW - 2 * kMargin,
        kSupremeOrbH - 2 * kMargin
    };
}

std::pair<ScreenBox, ScreenBox> TacticalGeometry::computeMoveCardGesture(int fromSlot, int toSlot) noexcept {
    if (fromSlot == toSlot) {
        return {ScreenBox{}, ScreenBox{}};
    }
    const ScreenBox fromBox = computeCardTapBox(fromSlot);
    const ScreenBox toBox = computeCardTapBox(toSlot);
    if (!fromBox.valid() || !toBox.valid()) {
        return {ScreenBox{}, ScreenBox{}};
    }
    return {fromBox, toBox};
}

} // namespace tgbot
