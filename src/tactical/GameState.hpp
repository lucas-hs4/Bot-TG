#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "tactical/KnowledgeBase.hpp"

namespace tgbot {

enum class BattlePhase {
    Unknown = 0,
    Planning,
    Animating,
    Victory,
    Defeat
};

enum class TeamSide {
    Ally = 0,
    Enemy
};

enum class ActionIntentType {
    Unknown = 0,
    Attack,
    Buff,
    Debuff,
    Heal,
    Ultimate,
    Control,
    None
};

const char* toString(BattlePhase phase) noexcept;
const char* toString(TeamSide side) noexcept;
const char* toString(ActionIntentType intent) noexcept;

struct BuffInstance {
    std::string buffId;
    int stacks = 1;
    int remainingTurns = -1;
    bool isDebuff = false;
};

struct HandCard {
    int slotIndex = -1;
    bool occupied = false;
    int ownerCharacterId = 0;
    int ownerUnitSlot = -1;
    int starRank = 0;
    bool hasWeakBadge = false;
    bool hasUniversalWeak = false;
    bool isPowerBurst = false;
    bool isEnergyCard = false;
    bool isUsable = true;
    double matchConfidence = 0.0;
};

struct UnitState {
    TeamSide side = TeamSide::Ally;
    int slotIndex = -1;
    bool isBackup = false;
    int characterId = 0;
    std::string name;
    AttributeId attribute = AttributeId::Unknown;

    bool alive = true;
    double hpRatio = 1.0;
    double shieldRatio = 0.0;
    std::optional<int> hpCurrent;
    std::optional<int> hpMax;
    std::optional<int> atkTotal;
    std::optional<int> defTotal;

    int weakCurrent = 0;
    int weakMax = 0;
    bool isStunned = false;
    int stunTurns = 0;
    bool isIncapacitated = false;
    bool isProvoking = false;
    int provokeTurns = 0;
    bool isDisrupted = false;

    int blockStacks = 0;
    double shieldHp = 0.0;
    bool isLethal = false;
    int lethalTurns = 0;
    int vulnerableTurns = 0;
    double vulnerablePct = 0.0;
    double atkBuffPct = 0.0;
    int atkBuffTurns = 0;
    double defBuffPct = 0.0;
    int defBuffTurns = 0;
    double dmgBuffPct = 0.0;
    int dmgBuffTurns = 0;
    double dmgReductionPct = 0.0;
    int dmgReductionTurns = 0;
    bool universalWeakActive = false;
    bool hasSmashPotential = false;
    bool cleansesWeakWithShield = false;

    bool isAlive() const noexcept { return alive; }

    ActionIntentType nextIntent = ActionIntentType::Unknown;
    std::vector<BuffInstance> buffs;

    int screenBarX = 0;
    int screenBarY = 0;
    int screenBarW = 0;
    int screenBarH = 0;
};

struct BattleState {
    std::string modeId;
    BattlePhase phase = BattlePhase::Unknown;
    int turnNumber = 0;
    int maxTurns = 0;
    int waveCurrent = 1;
    int waveTotal = 1;

    int maxActionSlots = 4;
    int usedActionSlots = 0;
    bool actionSlotsOccluded = false;
    double supremeGaugeRatio = 0.0;
    bool supremeSkillReady = false;
    bool supremeUsedThisTurn = false;
    std::string supremeSkillId;

    std::vector<UnitState> allies;
    std::vector<UnitState> enemies;
    std::array<HandCard, 7> hand{};

    int remainingActionSlots() const noexcept;
    std::string debugSummary() const;
};

}
