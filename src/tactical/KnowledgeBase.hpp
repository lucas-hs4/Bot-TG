#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tgbot {

enum class AttributeId {
    Unknown = 0,
    Strength,
    Skill,
    Speed,
    Psyche,
    Wit,
    Dst
};

enum class TierRank {
    Unknown = 0,
    R,
    SR,
    SSR,
    UR,
    SP
};

enum class OrganizationId {
    Unknown = 0,
    Ccg,
    Anteiku,
    AogiriTree,
    NoOrganization
};

enum class TacticRole {
    Unknown = 0,
    Dps,
    Support,
    Balance,
    Burst,
    Control
};

enum class BattleObjective {
    Unknown = 0,
    WinAndSurvive,
    StarConditions,
    MaxSingleHitNuke
};

struct AttributeRule {
    AttributeId id = AttributeId::Unknown;
    std::string key;
    std::string namePt;
    std::string shortPt;
    std::string nameEn;
    std::vector<AttributeId> beats;
    std::vector<AttributeId> weakTo;
};

struct AttributesConfig {
    double advantageMultiplier = 1.2;
    double disadvantageMultiplier = 0.8;
    std::unordered_map<AttributeId, AttributeRule> rules;
};

struct StatFactors {
    double atkFactor = 0.0;
    double defFactor = 0.0;
    double hpFactor = 0.0;
    double baseAtk = 0.0;
    double baseDef = 0.0;
    double baseHp = 0.0;
};

struct SkillRankDef {
    int stars = 0;
    std::optional<double> energy;
    std::string description;
};

struct ActiveSkillDef {
    std::string slot;
    std::vector<SkillRankDef> ranks;
};

struct PassiveDef {
    std::string name;
    std::string description;
};

struct GiftUpgradeDef {
    int slot = 0;
    std::string name;
    std::string description;
};

struct ExclusiveEquipmentDef {
    std::string name;
    std::vector<std::string> effects;
};

struct CharacterDef {
    std::string id;
    std::string name;
    TierRank tierRank = TierRank::Unknown;
    bool isCarnival = false;
    std::string baseRank;
    OrganizationId organization = OrganizationId::Unknown;
    std::vector<std::string> factionTags;
    TacticRole tacticRole = TacticRole::Unknown;
    std::optional<std::string> releaseDate;
    AttributeId attribute = AttributeId::Unknown;
    int rarity = 0;
    std::vector<int> weakRange;
    StatFactors statFactors;
    std::vector<ActiveSkillDef> activeSkills;
    std::vector<PassiveDef> passives;
    std::vector<GiftUpgradeDef> giftUpgrades;
    std::string starTalentDescription;
    ExclusiveEquipmentDef exclusiveEquipment;
    std::vector<std::string> bondPartnerIds;
    std::unordered_map<std::string, std::string> effectDefinitions;
};

struct SupremePassiveDef {
    std::string scope;
    std::string description;
};

struct SupremeSkillDef {
    std::string id;
    std::string name;
    bool unlocked = false;
    int rating = 0;
    int upgradesDone = 0;
    bool maxed = false;
    std::string target;
    int atkMultiplierPct = 0;
    std::string activeDescription;
    std::vector<SupremePassiveDef> rolledPassives;
};

struct RosterUnitEntry {
    std::string id;
    std::string name;
    std::optional<int> level;
    std::string tier;
    std::optional<std::string> grade;
    std::optional<int> stars;
    std::optional<std::string> assistantId;
};

struct RosterTeamDef {
    int slot = 0;
    std::string name;
    int totalCp = 0;
    std::string awakenedPowerId;
    std::vector<RosterUnitEntry> mainLineup;
    std::optional<RosterUnitEntry> reinforcement;
};

struct RosterDef {
    std::string snapshotDate;
    std::vector<RosterTeamDef> teams;
    std::vector<RosterUnitEntry> ownedLv350;
    std::vector<RosterUnitEntry> ownedNotableLv300;
    std::vector<std::string> unownedIds;
    std::vector<std::string> catalogOnlyIds;
};

struct PotentialSetBonusDef {
    int pieces = 0;
    std::string effect;
    std::string condition;
    std::string description;
    std::optional<double> value;
    std::optional<int> targets;
    std::optional<int> durationTurns;
    bool clearAll = false;
};

struct PotentialSetDef {
    std::string id;
    std::string nameEn;
    std::string namePt;
    std::vector<PotentialSetBonusDef> bonuses;
};

struct SystemsConfig {
    double supremeBondDamageDealtPct = 10.0;
    double supremeBondDamageTakenPct = -10.0;
    bool potentialSetsComplete = false;
    int potentialBoardTotalSlots = 9;
    std::unordered_map<std::string, PotentialSetDef> potentialSets;

    int weakMinRange = 3;
    int weakMaxRange = 6;
    int weakIncrementPerBreak = 1;
    int weakStacksPerHit = 1;
    int weakIncapacitatesTurns = 1;
    bool weakCancelsOnDamage = false;

    bool incapacitateCancelsOnAnyHit = true;
    double incapacitateDmgBonusOfficialPct = 100.0;
    double incapacitateDmgBonusRoulettePct = 35.0;

    int skillLevelDecreasePvpMin = 1;
    bool skillLevelDecreasePveCancelsLv1 = true;
    bool passiveLv3TriggersPowerBurst = false;
};

struct ModeScoringFormula {
    double baseScore = 0.0;
    double weightTotalDamage = 0.0;
    double weightBestSingleHit = 0.0;
    double weightAttributeAdvantageDamage = 0.0;
    double difficulty6BonusPct = 0.0;
};

struct ModeConfig {
    std::string id;
    std::string name;
    bool combatPlannerEnabled = false;
    BattleObjective objective = BattleObjective::Unknown;
    std::optional<bool> allowAssistants;
    int mainLineupSize = 4;
    int reinforcementSize = 1;
    std::optional<int> turnLimit;
    std::optional<double> borrowedUnitScorePenaltyPct;
    bool hasSkipButton = false;
    std::optional<ModeScoringFormula> scoringFormula;
    std::vector<AttributeId> specialAttributeLimitList;
    int specialAttributeMaxUnits = 0;
};

struct StrategicItemBaseStats {
    int atk = 0;
    int def = 0;
    int hp = 0;
    double universalAllStatsPct = 0.0;
    double universalDamageReductionPct = 0.0;
};

struct StrategicItemDef {
    std::string id;
    std::string nameEn;
    std::string namePt;
    std::string roleRestriction;
    bool lrOnly = false;
    bool worksInBackup = false;
    std::unordered_map<std::string, std::string> tierDescriptions;

    bool canEquip(TacticRole role) const;
};

struct StrategicItemsConfig {
    int maxSlotsPerUnit = 3;
    bool uniqueByName = true;
    std::unordered_map<std::string, StrategicItemBaseStats> rarityBaseStats;
    std::unordered_map<std::string, StrategicItemDef> items;
};

struct SpecialCellDef {
    std::string id;
    std::string heroId;
    std::string slotType;
    std::string rcType;
    int rarity = 0;
    std::string icon;
    std::string nameEn;
    std::string namePt;
    std::string uniqueSkillDescEn;
    std::string rcTypeSkillDescEn;
};

struct KnowledgeValidationReport {
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    bool ok() const noexcept { return errors.empty(); }
};

class KnowledgeBase {
public:
    bool loadFromDir(const std::filesystem::path& knowledgeDir);
    KnowledgeValidationReport validate() const;

    bool isLoaded() const noexcept { return loaded_; }
    std::size_t characterCount() const noexcept { return characters_.size(); }
    std::size_t supremeSkillCount() const noexcept { return supremeSkills_.size(); }

    const CharacterDef* findCharacter(const std::string& id) const;
    const SupremeSkillDef* findSupremeSkill(const std::string& id) const;
    double getAttributeMultiplier(AttributeId attacker, AttributeId defender) const;

    const AttributesConfig& attributes() const noexcept { return attributes_; }
    const RosterDef& roster() const noexcept { return roster_; }

    static AttributeId parseAttribute(const std::string& value);
    static TierRank parseTierRank(const std::string& value);
    static OrganizationId parseOrganization(const std::string& value);
    static TacticRole parseTacticRole(const std::string& value);

    std::size_t potentialSetCount() const noexcept { return systems_.potentialSets.size(); }
    std::size_t modeCount() const noexcept { return modes_.size(); }
    std::size_t strategicItemCount() const noexcept { return strategicItems_.items.size(); }
    std::size_t specialCellCount() const noexcept { return specialCells_.size(); }

    const PotentialSetDef* findPotentialSet(const std::string& id) const;
    const ModeConfig* findMode(const std::string& id) const;
    const StrategicItemDef* findStrategicItem(const std::string& id) const;
    const SpecialCellDef* findSpecialCell(const std::string& id) const;

    const SystemsConfig& systems() const noexcept { return systems_; }
    const StrategicItemsConfig& strategicItems() const noexcept { return strategicItems_; }

    static BattleObjective parseBattleObjective(const std::string& value);

private:
    bool loaded_ = false;
    AttributesConfig attributes_;
    std::unordered_map<std::string, CharacterDef> characters_;
    std::unordered_map<std::string, SupremeSkillDef> supremeSkills_;
    RosterDef roster_;

    SystemsConfig systems_;
    std::unordered_map<std::string, ModeConfig> modes_;
    StrategicItemsConfig strategicItems_;
    std::unordered_map<std::string, SpecialCellDef> specialCells_;
};

}