#pragma once

#include <array>
#include <utility>

#include "tactical/GameState.hpp"

namespace tgbot {

struct ScreenBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool valid() const noexcept { return w > 0 && h > 0; }
    int centerX() const noexcept { return x + w / 2; }
    int centerY() const noexcept { return y + h / 2; }
};

class TacticalGeometry {
public:
    static constexpr int kScreenW = 1280;
    static constexpr int kScreenH = 720;
    static constexpr std::array<int, 7> kCardX = {293, 387, 482, 576, 670, 765, 859};
    static constexpr int kCardY = 532;
    static constexpr int kCardW = 92;
    static constexpr int kCardH = 140;
    static constexpr int kTrunkOffsetY = 65;
    static constexpr int kSupremeOrbX = 174;
    static constexpr int kSupremeOrbY = 545;
    static constexpr int kSupremeOrbW = 116;
    static constexpr int kSupremeOrbH = 114;

    static ScreenBox computeCardTapBox(int cardSlot) noexcept;
    static ScreenBox computeEnemyTapBox(const UnitState& enemy) noexcept;
    static ScreenBox computeSupremeOrbTapBox() noexcept;
    static std::pair<ScreenBox, ScreenBox> computeMoveCardGesture(int fromSlot, int toSlot) noexcept;
};

} // namespace tgbot
