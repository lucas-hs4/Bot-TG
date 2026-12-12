#include "tactical/GameState.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace tgbot {

namespace {

const char* attributeToShortString(AttributeId attr) noexcept {
    switch (attr) {
        case AttributeId::Strength: return "STR";
        case AttributeId::Skill:    return "SKL";
        case AttributeId::Speed:    return "SPD";
        case AttributeId::Psyche:   return "PSY";
        case AttributeId::Wit:      return "WIT";
        case AttributeId::Dst:      return "DST";
        case AttributeId::Unknown:
        default:                    return "UNK";
    }
}

void appendUnitSummary(std::ostringstream& oss, const UnitState& u) {
    oss << "    [" << u.slotIndex << "] ";
    if (!u.name.empty()) {
        oss << u.name;
    } else if (u.characterId > 0) {
        oss << "char#" << u.characterId;
    } else {
        oss << "<unknown>";
    }
    if (u.characterId > 0 && !u.name.empty()) {
        oss << " (#" << u.characterId << ")";
    }
    if (u.isBackup) {
        oss << " [BACKUP]";
    }
    oss << " [" << attributeToShortString(u.attribute) << "]";

    if (!u.alive) {
        oss << " DEAD\n";
        return;
    }

    oss << " HP=" << std::fixed << std::setprecision(1) << (u.hpRatio * 100.0) << "%";
    if (u.hpCurrent.has_value() && u.hpMax.has_value()) {
        oss << " (" << *u.hpCurrent << "/" << *u.hpMax << ")";
    }
    if (u.atkTotal.has_value()) {
        oss << " ATK=" << *u.atkTotal;
    }
    if (u.defTotal.has_value()) {
        oss << " DEF=" << *u.defTotal;
    }
    if (u.shieldRatio > 0.0) {
        oss << " SHD=" << (u.shieldRatio * 100.0) << "%";
    }
    if (u.weakMax > 0) {
        oss << " WEAK=" << u.weakCurrent << "/" << u.weakMax;
    }
    if (u.isStunned)       oss << " [STUN]";
    if (u.isIncapacitated) oss << " [INCAP]";
    if (u.isProvoking)     oss << " [PROVOKE]";
    if (u.isDisrupted)     oss << " [DISRUPT]";
    if (u.side == TeamSide::Enemy && u.nextIntent != ActionIntentType::Unknown) {
        oss << " NEXT=" << toString(u.nextIntent);
    }
    if (!u.buffs.empty()) {
        oss << " buffs=" << u.buffs.size();
    }
    oss << '\n';
}

}

const char* toString(BattlePhase phase) noexcept {
    switch (phase) {
        case BattlePhase::Planning:  return "Planning";
        case BattlePhase::Animating: return "Animating";
        case BattlePhase::Victory:   return "Victory";
        case BattlePhase::Defeat:    return "Defeat";
        case BattlePhase::Unknown:
        default:                     return "Unknown";
    }
}

const char* toString(TeamSide side) noexcept {
    switch (side) {
        case TeamSide::Ally:  return "Ally";
        case TeamSide::Enemy: return "Enemy";
        default:              return "Unknown";
    }
}

const char* toString(ActionIntentType intent) noexcept {
    switch (intent) {
        case ActionIntentType::Attack:   return "Attack";
        case ActionIntentType::Buff:     return "Buff";
        case ActionIntentType::Debuff:   return "Debuff";
        case ActionIntentType::Heal:     return "Heal";
        case ActionIntentType::Ultimate: return "Ultimate";
        case ActionIntentType::Control:  return "Control";
        case ActionIntentType::None:     return "None";
        case ActionIntentType::Unknown:
        default:                         return "Unknown";
    }
}

int BattleState::remainingActionSlots() const noexcept {
    return std::max(0, maxActionSlots - usedActionSlots);
}

std::string BattleState::debugSummary() const {
    std::ostringstream oss;
    oss << "=== BattleState ===\n";
    oss << "  Mode: " << (modeId.empty() ? "<unspecified>" : modeId)
        << " | Phase: " << toString(phase) << '\n';
    oss << "  Turn: " << turnNumber;
    if (maxTurns > 0) {
        oss << "/" << maxTurns;
    }
    oss << " | Wave: " << waveCurrent << "/" << waveTotal << '\n';
    if (actionSlotsOccluded) {
        oss << "  Action Slots (VAZIO): OCCLUDED (modal open)\n";
    } else {
        oss << "  Action Slots (VAZIO): " << remainingActionSlots()
            << " remaining (" << usedActionSlots << "/" << maxActionSlots << " used)\n";
    }
    oss << "  Supreme: " << std::fixed << std::setprecision(1) << (supremeGaugeRatio * 100.0) << "%"
        << (supremeSkillReady ? " [READY]" : "");
    if (!supremeSkillId.empty()) {
        oss << " (" << supremeSkillId << ")";
    }
    oss << '\n';

    oss << "  Allies (" << allies.size() << "):\n";
    for (const auto& u : allies) {
        appendUnitSummary(oss, u);
    }

    oss << "  Enemies (" << enemies.size() << "):\n";
    for (const auto& u : enemies) {
        appendUnitSummary(oss, u);
    }

    oss << "  Hand (7 slots):\n";
    for (std::size_t i = 0; i < hand.size(); ++i) {
        const auto& c = hand[i];
        const int idx = (c.slotIndex >= 0) ? c.slotIndex : static_cast<int>(i);
        oss << "    [" << idx << "] ";
        if (!c.occupied) {
            oss << "EMPTY\n";
            continue;
        }
        if (c.isEnergyCard) {
            oss << "[ENERGY]";
        } else {
            oss << "char#" << c.ownerCharacterId
                << " (unit=" << c.ownerUnitSlot << ")";
        }
        oss << " " << c.starRank << "*";
        if (c.isPowerBurst)     oss << " [PB]";
        if (c.hasWeakBadge)     oss << " [WEAK]";
        if (c.hasUniversalWeak) oss << " [U-WEAK]";
        if (!c.isUsable)        oss << " [LOCKED]";
        oss << " conf=" << std::fixed << std::setprecision(2) << c.matchConfidence << '\n';
    }

    return oss.str();
}

}
