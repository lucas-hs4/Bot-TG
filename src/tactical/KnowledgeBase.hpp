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

private:
    bool loaded_ = false;
    AttributesConfig attributes_;
    std::unordered_map<std::string, CharacterDef> characters_;
    std::unordered_map<std::string, SupremeSkillDef> supremeSkills_;
    RosterDef roster_;
};

}