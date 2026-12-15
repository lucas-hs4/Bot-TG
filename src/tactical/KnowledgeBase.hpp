#pragma once

#include <array>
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

enum class ModeExecutionType {
    Unknown = 0,
    SuggestOnly,
    BuildAndSkip,
    TacticalCurrent,
    FullTactical,
    SuggestOrFull
};

struct ModeTeamRules {
    int mainSlots = 4;
    int reinforcementSlots = 1;
    int teamCount = 1;
    bool uniqueAcrossTeams = true;
    bool allowAssistants = false;
    bool allowBorrowedUnit = false;
    std::vector<AttributeId> allowedBaseAttributes;
    std::vector<AttributeId> flexAttributes;
    int maxFlexUnits = -1;
    std::vector<std::string> allowedFactions;
    bool supportsFactionFilter = false;
    bool supportsRequiredChars = false;
};

struct ModeConfig {
    std::string id;
    std::string name;
    std::string displayNamePt;
    bool combatPlannerEnabled = false;
    BattleObjective objective = BattleObjective::Unknown;
    ModeExecutionType executionMode = ModeExecutionType::Unknown;
    std::optional<bool> allowAssistants;
    int mainLineupSize = 4;
    int reinforcementSize = 1;
    std::optional<int> turnLimit;
    std::optional<double> borrowedUnitScorePenaltyPct;
    bool hasSkipButton = false;
    std::optional<ModeScoringFormula> scoringFormula;
    std::vector<AttributeId> specialAttributeLimitList;
    int specialAttributeMaxUnits = 0;
    ModeTeamRules teamRules;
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

struct ParsedEffectDef {
    std::string timing;
    std::string op;
    std::string target;
    std::string effectId;
    double value = 0.0;
    std::string scalingStat;
    int durationTurns = 0;
    double chancePct = 0.0;
    int maxStacks = 0;
    std::string condition;
};

struct ParsedActiveRankDef {
    int stars = 0;
    std::string scalingStat;
    double multiplierMinPct = 0.0;
    double multiplierMaxPct = 0.0;
    std::vector<ParsedEffectDef> effects;
};

struct ParsedActiveSkillDef {
    std::string target;
    std::string skillCategory;
    int hits = 1;
    std::vector<ParsedActiveRankDef> ranks;
};

struct ParsedPassiveDef {
    std::string slot;
    std::string sourceName;
    bool worksInBackup = false;
    std::string trigger;
    std::string condition;
    int minActionSlotsFloor = 0;
    std::vector<ParsedEffectDef> effects;
};

struct ParsedEffectModifierDef {
    std::string statOrMechanic;
    double value = 0.0;
    std::string condition;
};

struct ParsedNamedEffectDef {
    std::string id;
    std::string originalKey;
    std::string kind;
    int maxStacks = 0;
    int durationTurns = 0;
    std::string summary;
    std::vector<ParsedEffectModifierDef> modifiers;
};

struct ParsedCharacterSkillsDef {
    std::string id;
    std::string name;
    ParsedActiveSkillDef activeSkill;
    std::vector<ParsedPassiveDef> passives;
    std::unordered_map<std::string, ParsedNamedEffectDef> namedEffects;
    std::vector<std::string> unmodeledClauses;
};

struct DamageModelConfig {
    double defMitigationK = 1.0;
    double baseCritRate = 0.25;
    double baseCritMult = 1.50;
    double varianceMin = 0.95;
    double varianceMax = 1.05;
    double blockDamageMult = 0.15;
    double advantageMult = 1.20;
    double disadvantageMult = 0.80;
    double neutralMult = 1.00;
    double aoeDefaultMultFactor = 0.75;
    double enemyUltimateMult = 1.60;
    std::array<double, 3> fallbackSkillMultByStar{1.0, 1.5, 2.25};
    double minDamageFloor = 1.0;
};

struct EnergyConfig {
    double energyOnCardPlay = 10.0;
    double energyOnNaturalMerge = 10.0;
    double energyOnHitTaken = 5.0;
    double energyCard1Star = 10.0;
    double energyCard2Star = 50.0;
    double energyCard3Star = 100.0;
};

struct MechanicsConfig {
    int weakThresholdDefault = 4;
    int weakStunTurns = 1;
    double vulnerableDefaultPct = 25.0;
    double incapacitateBonusDmgPct = 35.0;
    double shieldBreakBonusDmgPct = 0.0;
    int shieldTurnEndWeakCleanse = 1;
};

struct ModeDamageMultiplier {
    double allyDmgMult = 1.0;
    double enemyDmgMult = 1.0;
    double enemyDmgTakenMult = 1.0;
};

struct CombatWeightsConfig {
    int version = 1;
    int calibrationSamples = 0;
    DamageModelConfig damage;
    EnergyConfig energy;
    MechanicsConfig mechanics;
    std::unordered_map<std::string, ModeDamageMultiplier> modeMultipliers;

    ModeDamageMultiplier getModeMultiplier(const std::string& modeId) const;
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
    static ModeExecutionType parseModeExecutionType(const std::string& value);

    std::size_t parsedSkillCount() const noexcept { return parsedSkills_.size(); }

    const ParsedCharacterSkillsDef* findParsedSkills(const std::string& characterId) const;

    const CombatWeightsConfig& combatWeights() const noexcept { return combatWeights_; }
    bool hasCombatWeightsFile() const noexcept { return combatWeightsLoaded_; }

private:
    bool loaded_ = false;
    bool combatWeightsLoaded_ = false;
    AttributesConfig attributes_;
    std::unordered_map<std::string, CharacterDef> characters_;
    std::unordered_map<std::string, SupremeSkillDef> supremeSkills_;
    RosterDef roster_;

    SystemsConfig systems_;
    std::unordered_map<std::string, ModeConfig> modes_;
    StrategicItemsConfig strategicItems_;
    std::unordered_map<std::string, SpecialCellDef> specialCells_;
    std::unordered_map<std::string, ParsedCharacterSkillsDef> parsedSkills_;
    CombatWeightsConfig combatWeights_;
};

}