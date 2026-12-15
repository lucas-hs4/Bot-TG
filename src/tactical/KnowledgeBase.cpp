#include "tactical/KnowledgeBase.hpp"

#include <algorithm>
#include <cctype>
#include <string>

#include <nlohmann/json.hpp>

#include "core/ConfigLoader.hpp"
#include "core/Logger.hpp"

namespace tgbot {

namespace {

std::string toLowerAscii(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string parseDescriptionField(const nlohmann::json& j, const char* key = "description") {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) {
        return {};
    }
    const auto& val = j[key];
    if (val.is_string()) {
        return val.get<std::string>();
    }
    if (val.is_array()) {
        std::string joined;
        for (const auto& item : val) {
            if (!item.is_string()) {
                continue;
            }
            if (!joined.empty()) {
                joined += '\n';
            }
            joined += item.get<std::string>();
        }
        return joined;
    }
    return {};
}

std::optional<std::string> parseOptionalString(const nlohmann::json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || j[key].is_null() || !j[key].is_string()) {
        return std::nullopt;
    }
    std::string val = j[key].get<std::string>();
    if (val.empty()) {
        return std::nullopt;
    }
    return val;
}

std::optional<int> parseOptionalInt(const nlohmann::json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || j[key].is_null() || !j[key].is_number_integer()) {
        return std::nullopt;
    }
    return j[key].get<int>();
}

std::optional<double> parseOptionalDouble(const nlohmann::json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || j[key].is_null() || !j[key].is_number()) {
        return std::nullopt;
    }
    return j[key].get<double>();
}

RosterUnitEntry parseRosterUnit(const nlohmann::json& j) {
    RosterUnitEntry unit;
    unit.id = j.value("id", "");
    unit.name = j.value("name", "");
    unit.level = parseOptionalInt(j, "level");
    unit.tier = j.value("tier", "");
    unit.grade = parseOptionalString(j, "grade");
    unit.stars = parseOptionalInt(j, "stars");
    unit.assistantId = parseOptionalString(j, "assistant_id");
    return unit;
}

void parseIdList(const nlohmann::json& arr, std::vector<std::string>& out) {
    if (!arr.is_array()) {
        return;
    }
    for (const auto& item : arr) {
        if (item.is_string()) {
            out.push_back(item.get<std::string>());
        } else if (item.is_object() && item.contains("id") && item["id"].is_string()) {
            out.push_back(item["id"].get<std::string>());
        }
    }
}

CharacterDef parseCharacter(const nlohmann::json& j) {
    CharacterDef ch;
    ch.id = j.at("id").get<std::string>();
    ch.name = j.value("name", "");
    ch.tierRank = KnowledgeBase::parseTierRank(j.value("tier_rank", ""));
    ch.isCarnival = j.value("is_carnival", false);
    ch.baseRank = j.value("base_rank", "");
    ch.organization = KnowledgeBase::parseOrganization(j.value("organization", ""));

    if (j.contains("faction_tags") && j["faction_tags"].is_array()) {
        for (const auto& tag : j["faction_tags"]) {
            if (tag.is_string()) {
                ch.factionTags.push_back(tag.get<std::string>());
            }
        }
    }

    ch.tacticRole = KnowledgeBase::parseTacticRole(j.value("tactic_role", ""));
    ch.releaseDate = parseOptionalString(j, "release_date");
    ch.attribute = KnowledgeBase::parseAttribute(j.value("attribute", ""));
    ch.rarity = j.value("rarity", 0);

    if (j.contains("weak_range") && j["weak_range"].is_array()) {
        for (const auto& w : j["weak_range"]) {
            if (w.is_number_integer()) {
                ch.weakRange.push_back(w.get<int>());
            }
        }
    }

    if (j.contains("stat_factors") && j["stat_factors"].is_object()) {
        const auto& sf = j["stat_factors"];
        ch.statFactors.atkFactor = sf.value("atk_factor", 0.0);
        ch.statFactors.defFactor = sf.value("def_factor", 0.0);
        ch.statFactors.hpFactor = sf.value("hp_factor", 0.0);
        ch.statFactors.baseAtk = sf.value("base_atk", 0.0);
        ch.statFactors.baseDef = sf.value("base_def", 0.0);
        ch.statFactors.baseHp = sf.value("base_hp", 0.0);
    }

    if (j.contains("active_skills") && j["active_skills"].is_array()) {
        for (const auto& skJson : j["active_skills"]) {
            ActiveSkillDef sk;
            sk.slot = skJson.value("slot", "");
            if (skJson.contains("ranks") && skJson["ranks"].is_array()) {
                for (const auto& rJson : skJson["ranks"]) {
                    SkillRankDef rank;
                    rank.stars = rJson.value("stars", 0);
                    rank.energy = parseOptionalDouble(rJson, "energy");
                    rank.description = parseDescriptionField(rJson);
                    sk.ranks.push_back(std::move(rank));
                }
            }
            ch.activeSkills.push_back(std::move(sk));
        }
    }

    if (j.contains("passives") && j["passives"].is_array()) {
        for (const auto& pJson : j["passives"]) {
            PassiveDef p;
            p.name = pJson.value("name", "");
            p.description = parseDescriptionField(pJson);
            ch.passives.push_back(std::move(p));
        }
    }

    if (j.contains("gift_upgrades") && j["gift_upgrades"].is_array()) {
        for (const auto& gJson : j["gift_upgrades"]) {
            GiftUpgradeDef g;
            g.slot = gJson.value("slot", 0);
            g.name = gJson.value("name", "");
            g.description = parseDescriptionField(gJson);
            ch.giftUpgrades.push_back(std::move(g));
        }
    }

    if (j.contains("star_talent") && j["star_talent"].is_object()) {
        ch.starTalentDescription = parseDescriptionField(j["star_talent"]);
    }

    if (j.contains("exclusive_equipment") && j["exclusive_equipment"].is_object()) {
        const auto& eq = j["exclusive_equipment"];
        ch.exclusiveEquipment.name = eq.value("name", "");
        if (eq.contains("effects") && eq["effects"].is_array()) {
            for (const auto& effJson : eq["effects"]) {
                ch.exclusiveEquipment.effects.push_back(parseDescriptionField(effJson));
            }
        }
    }

    if (j.contains("bonds") && j["bonds"].is_object() &&
        j["bonds"].contains("partners") && j["bonds"]["partners"].is_array()) {
        for (const auto& partner : j["bonds"]["partners"]) {
            if (partner.is_object() && partner.contains("id") && partner["id"].is_string()) {
                ch.bondPartnerIds.push_back(partner["id"].get<std::string>());
            }
        }
    }

    if (j.contains("effect_definitions") && j["effect_definitions"].is_object()) {
        for (const auto& [key, val] : j["effect_definitions"].items()) {
            if (val.is_string()) {
                ch.effectDefinitions.emplace(key, val.get<std::string>());
            }
        }
    }

    return ch;
}

ParsedEffectDef parseParsedEffect(const nlohmann::json& j) {
    ParsedEffectDef eff;
    eff.timing = j.value("timing", "");
    eff.op = j.value("op", "");
    eff.target = j.value("target", "");
    eff.effectId = j.value("effect_id", "");
    eff.value = j.value("value", 0.0);
    eff.scalingStat = j.value("scaling_stat", "");
    eff.durationTurns = j.value("duration_turns", 0);
    eff.chancePct = j.value("chance_pct", 0.0);
    eff.maxStacks = j.value("max_stacks", 0);
    eff.condition = j.value("condition", "");
    return eff;
}

ParsedCharacterSkillsDef parseCharacterSkills(const nlohmann::json& j) {
    ParsedCharacterSkillsDef ps;
    ps.id = j.at("id").get<std::string>();
    ps.name = j.value("name", "");

    if (j.contains("active_skill") && j["active_skill"].is_object()) {
        const auto& as = j["active_skill"];
        ps.activeSkill.target = as.value("target", "");
        ps.activeSkill.skillCategory = as.value("skill_category", "");
        ps.activeSkill.hits = as.value("hits", 1);
        if (as.contains("ranks") && as["ranks"].is_array()) {
            for (const auto& rJson : as["ranks"]) {
                ParsedActiveRankDef rank;
                rank.stars = rJson.value("stars", 0);
                rank.scalingStat = rJson.value("scaling_stat", "");
                rank.multiplierMinPct = rJson.value("multiplier_min_pct", 0.0);
                rank.multiplierMaxPct = rJson.value("multiplier_max_pct", 0.0);
                if (rJson.contains("effects") && rJson["effects"].is_array()) {
                    for (const auto& eJson : rJson["effects"]) {
                        rank.effects.push_back(parseParsedEffect(eJson));
                    }
                }
                ps.activeSkill.ranks.push_back(std::move(rank));
            }
        }
    }

    if (j.contains("passives") && j["passives"].is_array()) {
        for (const auto& pJson : j["passives"]) {
            ParsedPassiveDef pas;
            pas.slot = pJson.value("slot", "");
            pas.sourceName = pJson.value("source_name", "");
            pas.worksInBackup = pJson.value("works_in_backup", false);
            pas.trigger = pJson.value("trigger", "");
            pas.condition = pJson.value("condition", "");
            pas.minActionSlotsFloor = pJson.value("min_action_slots_floor", 0);
            if (pJson.contains("effects") && pJson["effects"].is_array()) {
                for (const auto& eJson : pJson["effects"]) {
                    pas.effects.push_back(parseParsedEffect(eJson));
                }
            }
            ps.passives.push_back(std::move(pas));
        }
    }

    if (j.contains("named_effects") && j["named_effects"].is_array()) {
        for (const auto& neJson : j["named_effects"]) {
            ParsedNamedEffectDef ne;
            ne.id = neJson.value("id", "");
            ne.originalKey = neJson.value("original_key", "");
            ne.kind = neJson.value("kind", "");
            ne.maxStacks = neJson.value("max_stacks", 0);
            ne.durationTurns = neJson.value("duration_turns", 0);
            ne.summary = neJson.value("summary", "");
            if (neJson.contains("modifiers") && neJson["modifiers"].is_array()) {
                for (const auto& mJson : neJson["modifiers"]) {
                    ParsedEffectModifierDef mod;
                    mod.statOrMechanic = mJson.value("stat_or_mechanic", "");
                    mod.value = mJson.value("value", 0.0);
                    mod.condition = mJson.value("condition", "");
                    ne.modifiers.push_back(std::move(mod));
                }
            }
            if (!ne.id.empty()) {
                const std::string neId = ne.id;
                ps.namedEffects.emplace(neId, std::move(ne));
            }
        }
    }

    if (j.contains("unmodeled_clauses") && j["unmodeled_clauses"].is_array()) {
        for (const auto& c : j["unmodeled_clauses"]) {
            if (c.is_string()) {
                ps.unmodeledClauses.push_back(c.get<std::string>());
            }
        }
    }

    return ps;
}

}

AttributeId KnowledgeBase::parseAttribute(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "strength") return AttributeId::Strength;
    if (low == "skill")    return AttributeId::Skill;
    if (low == "speed")    return AttributeId::Speed;
    if (low == "psyche")   return AttributeId::Psyche;
    if (low == "wit")      return AttributeId::Wit;
    if (low == "dst")      return AttributeId::Dst;
    return AttributeId::Unknown;
}

TierRank KnowledgeBase::parseTierRank(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "r")   return TierRank::R;
    if (low == "sr")  return TierRank::SR;
    if (low == "ssr") return TierRank::SSR;
    if (low == "ur")  return TierRank::UR;
    if (low == "sp")  return TierRank::SP;
    return TierRank::Unknown;
}

OrganizationId KnowledgeBase::parseOrganization(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "ccg")             return OrganizationId::Ccg;
    if (low == "anteiku")         return OrganizationId::Anteiku;
    if (low == "aogiri_tree")     return OrganizationId::AogiriTree;
    if (low == "no_organization") return OrganizationId::NoOrganization;
    return OrganizationId::Unknown;
}

TacticRole KnowledgeBase::parseTacticRole(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "dps")     return TacticRole::Dps;
    if (low == "support") return TacticRole::Support;
    if (low == "balance") return TacticRole::Balance;
    if (low == "burst")   return TacticRole::Burst;
    if (low == "control") return TacticRole::Control;
    return TacticRole::Unknown;
}

BattleObjective KnowledgeBase::parseBattleObjective(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "winandsurvive" || low == "win_and_survive")     return BattleObjective::WinAndSurvive;
    if (low == "starconditions" || low == "star_conditions")    return BattleObjective::StarConditions;
    if (low == "maxsinglehitnuke" || low == "max_single_hit_nuke") return BattleObjective::MaxSingleHitNuke;
    return BattleObjective::Unknown;
}

bool StrategicItemDef::canEquip(TacticRole role) const {
    const std::string low = toLowerAscii(roleRestriction);
    if (low == "universal") {
        return true;
    }
    if (role == TacticRole::Unknown) {
        return false;
    }
    return KnowledgeBase::parseTacticRole(low) == role;
}

bool KnowledgeBase::loadFromDir(const std::filesystem::path& knowledgeDir) {
    loaded_ = false;
    attributes_ = {};
    characters_.clear();
    supremeSkills_.clear();
    roster_ = {};
    systems_ = {};
    modes_.clear();
    strategicItems_ = {};
    specialCells_.clear();
    parsedSkills_.clear();

    auto& log = Logger::instance();

    const auto attrOpt = ConfigLoader::loadJsonFile(knowledgeDir / "attributes.json");
    if (!attrOpt.has_value()) {
        return false;
    }
    try {
        const auto& j = *attrOpt;
        attributes_.advantageMultiplier = j.value("advantage_damage_multiplier", 1.2);
        attributes_.disadvantageMultiplier = j.value("disadvantage_damage_multiplier", 0.8);

        if (j.contains("attributes") && j["attributes"].is_object()) {
            for (const auto& [key, item] : j["attributes"].items()) {
                AttributeRule rule;
                rule.id = parseAttribute(key);
                rule.key = key;
                rule.namePt = item.value("name_pt", "");
                rule.shortPt = item.value("short_pt", "");
                rule.nameEn = item.value("name_en", "");
                if (item.contains("beats") && item["beats"].is_array()) {
                    for (const auto& b : item["beats"]) {
                        if (b.is_string()) {
                            rule.beats.push_back(parseAttribute(b.get<std::string>()));
                        }
                    }
                }
                if (item.contains("weak_to") && item["weak_to"].is_array()) {
                    for (const auto& w : item["weak_to"]) {
                        if (w.is_string()) {
                            rule.weakTo.push_back(parseAttribute(w.get<std::string>()));
                        }
                    }
                }
                if (rule.id != AttributeId::Unknown) {
                    attributes_.rules.emplace(rule.id, std::move(rule));
                }
            }
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear attributes.json: " + std::string(e.what()));
        return false;
    }

    const auto charsOpt = ConfigLoader::loadJsonFile(knowledgeDir / "characters.json");
    if (!charsOpt.has_value()) {
        return false;
    }
    try {
        const auto& root = *charsOpt;
        const nlohmann::json* listPtr = nullptr;
        if (root.is_array()) {
            listPtr = &root;
        } else if (root.is_object() && root.contains("characters")) {
            listPtr = &root["characters"];
        }

        if (listPtr != nullptr && listPtr->is_array()) {
            characters_.reserve(listPtr->size());
            for (const auto& item : *listPtr) {
                CharacterDef ch = parseCharacter(item);
                const std::string id = ch.id;
                characters_.emplace(id, std::move(ch));
            }
        } else if (listPtr != nullptr && listPtr->is_object()) {
            characters_.reserve(listPtr->size());
            for (const auto& [key, item] : listPtr->items()) {
                CharacterDef ch = parseCharacter(item);
                const std::string id = ch.id.empty() ? key : ch.id;
                ch.id = id;
                characters_.emplace(id, std::move(ch));
            }
        } else {
            log.error("Estrutura raiz inesperada em characters.json.");
            return false;
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear characters.json: " + std::string(e.what()));
        return false;
    }

    const auto supOpt = ConfigLoader::loadJsonFile(knowledgeDir / "supreme_skills.json");
    if (!supOpt.has_value()) {
        return false;
    }
    try {
        const auto& j = *supOpt;
        if (j.contains("supreme_skills") && j["supreme_skills"].is_array()) {
            for (const auto& sJson : j["supreme_skills"]) {
                SupremeSkillDef s;
                s.id = sJson.at("id").get<std::string>();
                s.name = sJson.value("name", "");
                s.unlocked = sJson.value("unlocked", false);
                s.rating = sJson.value("rating", 0);
                s.upgradesDone = sJson.value("upgrades_done", 0);
                s.maxed = sJson.value("maxed", false);
                if (sJson.contains("active_effect") && sJson["active_effect"].is_object()) {
                    const auto& ae = sJson["active_effect"];
                    s.target = ae.value("target", "");
                    s.atkMultiplierPct = ae.value("atk_multiplier_pct", 0);
                    s.activeDescription = parseDescriptionField(ae);
                }
                if (sJson.contains("rolled_passives") && sJson["rolled_passives"].is_array()) {
                    for (const auto& rp : sJson["rolled_passives"]) {
                        SupremePassiveDef p;
                        p.scope = rp.value("scope", "");
                        p.description = parseDescriptionField(rp);
                        s.rolledPassives.push_back(std::move(p));
                    }
                }
                const std::string id = s.id;
                supremeSkills_.emplace(id, std::move(s));
            }
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear supreme_skills.json: " + std::string(e.what()));
        return false;
    }

    const auto rosterOpt = ConfigLoader::loadJsonFile(knowledgeDir / "roster.json");
    if (!rosterOpt.has_value()) {
        return false;
    }
    try {
        const auto& j = *rosterOpt;
        roster_.snapshotDate = j.value("snapshot_date", "");

        if (j.contains("teams") && j["teams"].is_array()) {
            for (const auto& tJson : j["teams"]) {
                RosterTeamDef team;
                team.slot = tJson.value("slot", 0);
                team.name = tJson.value("name", "");
                team.totalCp = tJson.value("total_cp", 0);
                team.awakenedPowerId = tJson.value("awakened_power_id", "");

                if (tJson.contains("main_lineup") && tJson["main_lineup"].is_array()) {
                    for (const auto& uJson : tJson["main_lineup"]) {
                        team.mainLineup.push_back(parseRosterUnit(uJson));
                    }
                }
                if (tJson.contains("reinforcement") && tJson["reinforcement"].is_object()) {
                    team.reinforcement = parseRosterUnit(tJson["reinforcement"]);
                }
                roster_.teams.push_back(std::move(team));
            }
        }

        if (j.contains("owned_lv350_units") && j["owned_lv350_units"].is_array()) {
            for (const auto& uJson : j["owned_lv350_units"]) {
                roster_.ownedLv350.push_back(parseRosterUnit(uJson));
            }
        }
        if (j.contains("owned_notable_lv300_units") && j["owned_notable_lv300_units"].is_array()) {
            for (const auto& uJson : j["owned_notable_lv300_units"]) {
                roster_.ownedNotableLv300.push_back(parseRosterUnit(uJson));
            }
        }
        if (j.contains("unowned_ids")) {
            parseIdList(j["unowned_ids"], roster_.unownedIds);
        }
        if (j.contains("catalog_only_not_in_game_screen")) {
            parseIdList(j["catalog_only_not_in_game_screen"], roster_.catalogOnlyIds);
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear roster.json: " + std::string(e.what()));
        return false;
    }

    const auto sysOpt = ConfigLoader::loadJsonFile(knowledgeDir / "systems.json");
    if (!sysOpt.has_value()) {
        return false;
    }
    try {
        const auto& sysJson = *sysOpt;
        if (sysJson.contains("supreme_bond") && sysJson["supreme_bond"].is_object() &&
            sysJson["supreme_bond"].contains("effects") && sysJson["supreme_bond"]["effects"].is_object()) {
            const auto& eff = sysJson["supreme_bond"]["effects"];
            systems_.supremeBondDamageDealtPct = eff.value("damage_dealt_pct", 10.0);
            systems_.supremeBondDamageTakenPct = eff.value("damage_taken_pct", -10.0);
        }

        if (sysJson.contains("potential_sets") && sysJson["potential_sets"].is_object()) {
            const auto& ps = sysJson["potential_sets"];
            systems_.potentialSetsComplete = ps.value("complete", false);
            if (ps.contains("board") && ps["board"].is_object()) {
                systems_.potentialBoardTotalSlots = ps["board"].value("total_slots", 9);
            }
            if (ps.contains("sets") && ps["sets"].is_array()) {
                for (const auto& sJson : ps["sets"]) {
                    PotentialSetDef setDef;
                    setDef.id = sJson.at("id").get<std::string>();
                    setDef.nameEn = sJson.value("name_en", "");
                    setDef.namePt = sJson.value("name_pt", "");
                    if (sJson.contains("bonuses") && sJson["bonuses"].is_array()) {
                        for (const auto& bJson : sJson["bonuses"]) {
                            PotentialSetBonusDef bonus;
                            bonus.pieces = bJson.value("pieces", 0);
                            bonus.effect = bJson.value("effect", "");
                            bonus.condition = bJson.value("condition", "");
                            bonus.description = parseDescriptionField(bJson);
                            bonus.value = parseOptionalDouble(bJson, "value");
                            bonus.targets = parseOptionalInt(bJson, "targets");
                            bonus.durationTurns = parseOptionalInt(bJson, "duration_turns");
                            bonus.clearAll = bJson.value("clear_all", false);
                            setDef.bonuses.push_back(std::move(bonus));
                        }
                    }
                    const std::string id = setDef.id;
                    systems_.potentialSets.emplace(id, std::move(setDef));
                }
            }
        }

        if (sysJson.contains("combat_core_rules") && sysJson["combat_core_rules"].is_object()) {
            const auto& cr = sysJson["combat_core_rules"];
            if (cr.contains("weak") && cr["weak"].is_object()) {
                const auto& w = cr["weak"];
                if (w.contains("weak_range") && w["weak_range"].is_array() && w["weak_range"].size() == 2) {
                    systems_.weakMinRange = w["weak_range"][0].get<int>();
                    systems_.weakMaxRange = w["weak_range"][1].get<int>();
                }
                systems_.weakIncrementPerBreak = w.value("threshold_increment_per_break", 1);
                systems_.weakStacksPerHit = w.value("stacks_per_hit", 1);
                systems_.weakIncapacitatesTurns = w.value("incapacitates_turns", 1);
                systems_.weakCancelsOnDamage = w.value("cancels_on_damage", false);
            }
            if (cr.contains("incapacitate") && cr["incapacitate"].is_object()) {
                const auto& inc = cr["incapacitate"];
                systems_.incapacitateCancelsOnAnyHit = inc.value("cancels_on_any_hit", true);
                systems_.incapacitateDmgBonusOfficialPct = inc.value("damage_taken_bonus_pct_official_guide", 100.0);
                systems_.incapacitateDmgBonusRoulettePct = inc.value("damage_taken_bonus_pct_roulette_tactic", 35.0);
            }
            if (cr.contains("skill_levels_decreased") && cr["skill_levels_decreased"].is_object()) {
                const auto& dec = cr["skill_levels_decreased"];
                systems_.skillLevelDecreasePvpMin = dec.value("pvp_min_level", 1);
                systems_.skillLevelDecreasePveCancelsLv1 = dec.value("pve_dungeon_cancel_lv1", true);
            }
            if (cr.contains("skill_levels_increased") && cr["skill_levels_increased"].is_object()) {
                systems_.passiveLv3TriggersPowerBurst =
                    cr["skill_levels_increased"].value("passive_lv3_triggers_power_burst", false);
            }
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear systems.json: " + std::string(e.what()));
        return false;
    }

    const auto modesOpt = ConfigLoader::loadJsonFile(knowledgeDir / "modes.json");
    if (!modesOpt.has_value()) {
        return false;
    }
    try {
        const auto& modesJson = *modesOpt;
        if (modesJson.contains("modes") && modesJson["modes"].is_object()) {
            for (const auto& [modeId, mJson] : modesJson["modes"].items()) {
                ModeConfig mode;
                mode.id = modeId;
                mode.name = mJson.value("name", "");
                mode.displayNamePt = mJson.value("display_name_pt", mode.name);
                mode.combatPlannerEnabled = mJson.value("combat_planner_enabled", false);
                mode.objective = parseBattleObjective(mJson.value("objective", ""));
                mode.executionMode = parseModeExecutionType(mJson.value("execution_mode", ""));
                if (mJson.contains("allow_assistants") && mJson["allow_assistants"].is_boolean()) {
                    mode.allowAssistants = mJson["allow_assistants"].get<bool>();
                }
                if (mJson.contains("team_size") && mJson["team_size"].is_object()) {
                    mode.mainLineupSize = mJson["team_size"].value("main_lineup", 4);
                    mode.reinforcementSize = mJson["team_size"].value("reinforcement", 1);
                }
                mode.teamRules.mainSlots = mode.mainLineupSize;
                mode.teamRules.reinforcementSlots = mode.reinforcementSize;
                if (mode.allowAssistants.has_value()) {
                    mode.teamRules.allowAssistants = *mode.allowAssistants;
                }
                if (mJson.contains("team_rules") && mJson["team_rules"].is_object()) {
                    const auto& tr = mJson["team_rules"];
                    mode.teamRules.mainSlots = tr.value("main_slots", mode.teamRules.mainSlots);
                    mode.teamRules.reinforcementSlots = tr.value("reinforcement_slots", mode.teamRules.reinforcementSlots);
                    mode.teamRules.teamCount = tr.value("team_count", 1);
                    mode.teamRules.uniqueAcrossTeams = tr.value("unique_across_teams", true);
                    mode.teamRules.allowAssistants = tr.value("allow_assistants", mode.teamRules.allowAssistants);
                    mode.teamRules.allowBorrowedUnit = tr.value("allow_borrowed_unit", false);
                    mode.teamRules.maxFlexUnits = tr.value("max_flex_units", -1);
                    mode.teamRules.supportsFactionFilter = tr.value("supports_faction_filter", false);
                    mode.teamRules.supportsRequiredChars = tr.value("supports_required_chars", false);
                    if (tr.contains("allowed_base_attributes") && tr["allowed_base_attributes"].is_array()) {
                        for (const auto& av : tr["allowed_base_attributes"]) {
                            if (av.is_string()) {
                                mode.teamRules.allowedBaseAttributes.push_back(parseAttribute(av.get<std::string>()));
                            }
                        }
                    }
                    if (tr.contains("flex_attributes") && tr["flex_attributes"].is_array()) {
                        for (const auto& av : tr["flex_attributes"]) {
                            if (av.is_string()) {
                                mode.teamRules.flexAttributes.push_back(parseAttribute(av.get<std::string>()));
                            }
                        }
                    }
                    if (tr.contains("allowed_factions") && tr["allowed_factions"].is_array()) {
                        for (const auto& fv : tr["allowed_factions"]) {
                            if (fv.is_string()) {
                                mode.teamRules.allowedFactions.push_back(fv.get<std::string>());
                            }
                        }
                    }
                }
                mode.turnLimit = parseOptionalInt(mJson, "turn_limit");
                mode.borrowedUnitScorePenaltyPct = parseOptionalDouble(mJson, "borrowed_unit_score_penalty_pct");
                mode.hasSkipButton = mJson.value("has_skip_button", false);

                if (mJson.contains("scoring_formula") && mJson["scoring_formula"].is_object()) {
                    const auto& sf = mJson["scoring_formula"];
                    ModeScoringFormula formula;
                    formula.baseScore = sf.value("base_score", 0.0);
                    if (sf.contains("weights") && sf["weights"].is_object()) {
                        const auto& wt = sf["weights"];
                        formula.weightTotalDamage = wt.value("total_damage", 0.0);
                        formula.weightBestSingleHit = wt.value("best_single_hit", 0.0);
                        formula.weightAttributeAdvantageDamage = wt.value("attribute_advantage_damage", 0.0);
                    }
                    formula.difficulty6BonusPct = sf.value("difficulty_6_bonus_pct", 0.0);
                    mode.scoringFormula = formula;
                }

                if (mJson.contains("special_attribute_limit") && mJson["special_attribute_limit"].is_object()) {
                    const auto& sal = mJson["special_attribute_limit"];
                    mode.specialAttributeMaxUnits = sal.value("max_units", 0);
                    if (sal.contains("attributes") && sal["attributes"].is_array()) {
                        for (const auto& attrVal : sal["attributes"]) {
                            if (attrVal.is_string()) {
                                mode.specialAttributeLimitList.push_back(parseAttribute(attrVal.get<std::string>()));
                            }
                        }
                    }
                }
                modes_.emplace(modeId, std::move(mode));
            }
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear modes.json: " + std::string(e.what()));
        return false;
    }

    const auto siOpt = ConfigLoader::loadJsonFile(knowledgeDir / "strategic_items.json");
    if (!siOpt.has_value()) {
        return false;
    }
    try {
        const auto& siJson = *siOpt;
        if (siJson.contains("equip_rules") && siJson["equip_rules"].is_object()) {
            const auto& er = siJson["equip_rules"];
            strategicItems_.maxSlotsPerUnit = er.value("max_slots_per_unit", 3);
            strategicItems_.uniqueByName = er.value("unique_by_name", true);
        }
        if (siJson.contains("rarity_base_stats") && siJson["rarity_base_stats"].is_object()) {
            for (const auto& [rarKey, rJson] : siJson["rarity_base_stats"].items()) {
                StrategicItemBaseStats stats;
                stats.atk = rJson.value("atk", 0);
                stats.def = rJson.value("def", 0);
                stats.hp = rJson.value("hp", 0);
                if (rJson.contains("universal_passive") && rJson["universal_passive"].is_object()) {
                    const auto& up = rJson["universal_passive"];
                    stats.universalAllStatsPct = up.value("all_stats_pct", 0.0);
                    stats.universalDamageReductionPct = up.value("damage_reduction_pct", 0.0);
                }
                strategicItems_.rarityBaseStats.emplace(toLowerAscii(rarKey), stats);
            }
        }
        if (siJson.contains("items") && siJson["items"].is_array()) {
            strategicItems_.items.reserve(siJson["items"].size());
            for (const auto& itJson : siJson["items"]) {
                StrategicItemDef item;
                item.id = itJson.at("id").get<std::string>();
                item.nameEn = itJson.value("name_en", "");
                item.namePt = itJson.value("name_pt", "");
                item.roleRestriction = itJson.value("role_restriction", "");
                item.lrOnly = itJson.value("lr_only", false);
                item.worksInBackup = itJson.value("works_in_backup", false);
                if (itJson.contains("tiers") && itJson["tiers"].is_object()) {
                    for (const auto& [tierKey, tierVal] : itJson["tiers"].items()) {
                        item.tierDescriptions.emplace(toLowerAscii(tierKey), parseDescriptionField(tierVal));
                    }
                }
                const std::string id = item.id;
                strategicItems_.items.emplace(id, std::move(item));
            }
        }
    } catch (const nlohmann::json::exception& e) {
        log.error("Erro ao parsear strategic_items.json: " + std::string(e.what()));
        return false;
    }

    const std::filesystem::path scPath = knowledgeDir / "special_cells.json";
    if (std::filesystem::exists(scPath)) {
        const auto scOpt = ConfigLoader::loadJsonFile(scPath);
        if (!scOpt.has_value()) {
            return false;
        }
        try {
            const auto& scJson = *scOpt;
            if (scJson.contains("special_cells") && scJson["special_cells"].is_array()) {
                specialCells_.reserve(scJson["special_cells"].size());
                for (const auto& cJson : scJson["special_cells"]) {
                    SpecialCellDef cell;
                    cell.id = cJson.at("id").get<std::string>();
                    cell.heroId = cJson.value("hero_id", "");
                    cell.slotType = cJson.value("slot_type", "");
                    cell.rcType = cJson.value("rc_type", "");
                    cell.rarity = cJson.value("rarity", 0);
                    cell.icon = cJson.value("icon", "");
                    cell.nameEn = cJson.value("name_en", "");
                    cell.namePt = cJson.value("name_pt", "");
                    if (cJson.contains("unique_skill") && cJson["unique_skill"].is_object()) {
                        cell.uniqueSkillDescEn = cJson["unique_skill"].value("desc_en", "");
                    }
                    if (cJson.contains("rc_type_skill") && cJson["rc_type_skill"].is_object()) {
                        cell.rcTypeSkillDescEn = cJson["rc_type_skill"].value("desc_en", "");
                    }
                    const std::string id = cell.id;
                    specialCells_.emplace(id, std::move(cell));
                }
            }
        } catch (const nlohmann::json::exception& e) {
            log.error("Erro ao parsear special_cells.json: " + std::string(e.what()));
            return false;
        }
    }

    const std::filesystem::path spPath = knowledgeDir / "skills_parsed.json";
    if (std::filesystem::exists(spPath)) {
        const auto spOpt = ConfigLoader::loadJsonFile(spPath);
        if (!spOpt.has_value()) {
            return false;
        }
        try {
            const auto& spJson = *spOpt;
            if (spJson.contains("characters") && spJson["characters"].is_array()) {
                parsedSkills_.reserve(spJson["characters"].size());
                for (const auto& chJson : spJson["characters"]) {
                    ParsedCharacterSkillsDef ps = parseCharacterSkills(chJson);
                    const std::string id = ps.id;
                    parsedSkills_.emplace(id, std::move(ps));
                }
            }
        } catch (const nlohmann::json::exception& e) {
            log.error("Erro ao parsear skills_parsed.json: " + std::string(e.what()));
            return false;
        }
    }

    const std::filesystem::path cwPath = knowledgeDir / "combat_weights.json";
    combatWeights_ = CombatWeightsConfig{};
    combatWeights_.modeMultipliers["default"] = ModeDamageMultiplier{};
    combatWeightsLoaded_ = false;
    if (std::filesystem::exists(cwPath)) {
        const auto cwOpt = ConfigLoader::loadJsonFile(cwPath);
        if (!cwOpt.has_value()) {
            return false;
        }
        try {
            const auto& cwJson = *cwOpt;
            combatWeights_.version = cwJson.value("version", 1);
            combatWeights_.calibrationSamples = cwJson.value("calibration_samples", 0);

            if (cwJson.contains("damage") && cwJson["damage"].is_object()) {
                const auto& d = cwJson["damage"];
                combatWeights_.damage.defMitigationK = d.value("def_mitigation_k", 1.0);
                combatWeights_.damage.baseCritRate = d.value("base_crit_rate", 0.25);
                combatWeights_.damage.baseCritMult = d.value("base_crit_mult", 1.50);
                combatWeights_.damage.varianceMin = d.value("variance_min", 0.95);
                combatWeights_.damage.varianceMax = d.value("variance_max", 1.05);
                combatWeights_.damage.blockDamageMult = d.value("block_damage_mult", 0.15);
                combatWeights_.damage.advantageMult = d.value("advantage_mult", 1.20);
                combatWeights_.damage.disadvantageMult = d.value("disadvantage_mult", 0.80);
                combatWeights_.damage.neutralMult = d.value("neutral_mult", 1.00);
                combatWeights_.damage.aoeDefaultMultFactor = d.value("aoe_default_mult_factor", 0.75);
                combatWeights_.damage.enemyUltimateMult = d.value("enemy_ultimate_mult", 1.60);
                combatWeights_.damage.minDamageFloor = d.value("min_damage_floor", 1.0);
                if (d.contains("fallback_skill_mult_by_star") &&
                    d["fallback_skill_mult_by_star"].is_array() &&
                    d["fallback_skill_mult_by_star"].size() == 3) {
                    for (std::size_t i = 0; i < 3; ++i) {
                        combatWeights_.damage.fallbackSkillMultByStar[i] =
                            d["fallback_skill_mult_by_star"][i].get<double>();
                    }
                }
            }

            if (cwJson.contains("energy") && cwJson["energy"].is_object()) {
                const auto& e = cwJson["energy"];
                combatWeights_.energy.energyOnCardPlay = e.value("energy_on_card_play", 10.0);
                combatWeights_.energy.energyOnNaturalMerge = e.value("energy_on_natural_merge", 10.0);
                combatWeights_.energy.energyOnHitTaken = e.value("energy_on_hit_taken", 5.0);
                combatWeights_.energy.energyCard1Star = e.value("energy_card_1star", 10.0);
                combatWeights_.energy.energyCard2Star = e.value("energy_card_2star", 50.0);
                combatWeights_.energy.energyCard3Star = e.value("energy_card_3star", 100.0);
            }

            if (cwJson.contains("mechanics") && cwJson["mechanics"].is_object()) {
                const auto& m = cwJson["mechanics"];
                combatWeights_.mechanics.weakThresholdDefault = m.value("weak_threshold_default", 4);
                combatWeights_.mechanics.weakStunTurns = m.value("weak_stun_turns", 1);
                combatWeights_.mechanics.vulnerableDefaultPct = m.value("vulnerable_default_pct", 25.0);
                combatWeights_.mechanics.incapacitateBonusDmgPct = m.value("incapacitate_bonus_dmg_pct", 35.0);
                combatWeights_.mechanics.shieldBreakBonusDmgPct = m.value("shield_break_bonus_dmg_pct", 0.0);
                combatWeights_.mechanics.shieldTurnEndWeakCleanse = m.value("shield_turn_end_weak_cleanse", 1);
            }

            if (cwJson.contains("mode_multipliers") && cwJson["mode_multipliers"].is_object()) {
                combatWeights_.modeMultipliers.clear();
                for (auto it = cwJson["mode_multipliers"].begin();
                     it != cwJson["mode_multipliers"].end(); ++it) {
                    if (!it.value().is_object()) {
                        continue;
                    }
                    ModeDamageMultiplier mm;
                    mm.allyDmgMult = it.value().value("ally_dmg_mult", 1.0);
                    mm.enemyDmgMult = it.value().value("enemy_dmg_mult", 1.0);
                    mm.enemyDmgTakenMult = it.value().value("enemy_dmg_taken_mult", 1.0);
                    combatWeights_.modeMultipliers.emplace(it.key(), mm);
                }
                if (combatWeights_.modeMultipliers.find("default") ==
                    combatWeights_.modeMultipliers.end()) {
                    combatWeights_.modeMultipliers["default"] = ModeDamageMultiplier{};
                }
            }
            combatWeightsLoaded_ = true;
        } catch (const nlohmann::json::exception& e) {
            log.error("Erro ao parsear combat_weights.json: " + std::string(e.what()));
            return false;
        }
    }

    loaded_ = true;
    log.info("KnowledgeBase carregada: " + std::to_string(characters_.size()) +
             " personagens, " + std::to_string(supremeSkills_.size()) +
             " supremas, " + std::to_string(roster_.teams.size()) +
             " times, " + std::to_string(systems_.potentialSets.size()) +
             " sets potencial, " + std::to_string(modes_.size()) +
             " modos, " + std::to_string(strategicItems_.items.size()) +
             " itens estrategicos, " + std::to_string(specialCells_.size()) +
             " celulas especiais, " + std::to_string(parsedSkills_.size()) + " skills parseadas.");
    return true;
}

KnowledgeValidationReport KnowledgeBase::validate() const {
    KnowledgeValidationReport report;
    if (!loaded_) {
        report.errors.push_back("KnowledgeBase nao foi carregada.");
        return report;
    }
    if (characters_.empty()) {
        report.errors.push_back("characters.json nao possui nenhum personagem.");
    }
    if (attributes_.rules.empty()) {
        report.errors.push_back("attributes.json nao possui regras de atributo.");
    }

    auto requireChar = [&](const std::string& id, const std::string& context) {
        if (id.empty()) {
            report.errors.push_back(context + ": id vazio.");
            return;
        }
        if (characters_.find(id) == characters_.end()) {
            report.errors.push_back(context + ": personagem '" + id + "' nao existe em characters.json.");
        }
    };

    for (const auto& [id, ch] : characters_) {
        if (ch.attribute == AttributeId::Unknown ||
            attributes_.rules.find(ch.attribute) == attributes_.rules.end()) {
            report.errors.push_back("Character '" + id + "' (" + ch.name + "): atributo invalido.");
        }
        if (ch.tierRank == TierRank::Unknown) {
            report.warnings.push_back("Character '" + id + "': tier_rank desconhecido.");
        }
        if (ch.organization == OrganizationId::Unknown) {
            report.warnings.push_back("Character '" + id + "': organization desconhecida.");
        }
        if (ch.tacticRole == TacticRole::Unknown) {
            report.warnings.push_back("Character '" + id + "': tactic_role desconhecido.");
        }
        for (const auto& partnerId : ch.bondPartnerIds) {
            if (characters_.find(partnerId) == characters_.end()) {
                report.warnings.push_back("Character '" + id + "': bond partner '" + partnerId + "' nao encontrado.");
            }
        }
    }

    for (const auto& team : roster_.teams) {
        const std::string ctx = "roster.teams[" + std::to_string(team.slot) + "]";
        if (team.awakenedPowerId.empty() ||
            supremeSkills_.find(team.awakenedPowerId) == supremeSkills_.end()) {
            report.errors.push_back(ctx + ": awakened_power_id '" + team.awakenedPowerId +
                                    "' nao existe em supreme_skills.json.");
        }
        for (const auto& unit : team.mainLineup) {
            requireChar(unit.id, ctx + ".main_lineup");
            if (unit.assistantId.has_value()) {
                requireChar(*unit.assistantId, ctx + ".main_lineup.assistant_id");
            }
        }
        if (team.reinforcement.has_value()) {
            requireChar(team.reinforcement->id, ctx + ".reinforcement");
            if (team.reinforcement->assistantId.has_value()) {
                requireChar(*team.reinforcement->assistantId, ctx + ".reinforcement.assistant_id");
            }
        }
    }

    for (const auto& u : roster_.ownedLv350) {
        requireChar(u.id, "roster.owned_lv350_units");
    }
    for (const auto& u : roster_.ownedNotableLv300) {
        requireChar(u.id, "roster.owned_notable_lv300_units");
    }
    for (const auto& id : roster_.unownedIds) {
        requireChar(id, "roster.unowned_ids");
    }
    for (const auto& id : roster_.catalogOnlyIds) {
        requireChar(id, "roster.catalog_only_not_in_game_screen");
    }

    if (systems_.potentialSets.empty()) {
        report.errors.push_back("systems.json nao possui conjuntos de Potencial.");
    }
    if (modes_.empty()) {
        report.errors.push_back("modes.json nao possui nenhum modo cadastrado.");
    }
    for (const auto& [modeId, mode] : modes_) {
        for (AttributeId attr : mode.specialAttributeLimitList) {
            if (attr == AttributeId::Unknown) {
                report.errors.push_back("modes.json['" + modeId + "']: atributo invalido em special_attribute_limit.");
            }
        }
        if (mode.teamRules.mainSlots < 1 || mode.teamRules.mainSlots > 4) {
            report.errors.push_back("modes.json['" + modeId + "']: team_rules.main_slots deve estar em [1, 4].");
        }
        if (mode.teamRules.reinforcementSlots < 0 || mode.teamRules.reinforcementSlots > 1) {
            report.errors.push_back("modes.json['" + modeId + "']: team_rules.reinforcement_slots deve estar em [0, 1].");
        }
        if (mode.teamRules.teamCount < 1) {
            report.errors.push_back("modes.json['" + modeId + "']: team_rules.team_count deve ser >= 1.");
        }
        for (AttributeId attr : mode.teamRules.allowedBaseAttributes) {
            if (attr == AttributeId::Unknown) {
                report.errors.push_back("modes.json['" + modeId + "']: atributo invalido em allowed_base_attributes.");
            }
        }
        for (AttributeId attr : mode.teamRules.flexAttributes) {
            if (attr == AttributeId::Unknown) {
                report.errors.push_back("modes.json['" + modeId + "']: atributo invalido em flex_attributes.");
            }
        }
    }

    if (strategicItems_.items.empty()) {
        report.errors.push_back("strategic_items.json nao possui nenhum item.");
    }
    for (const auto& [itemId, item] : strategicItems_.items) {
        const std::string lowRole = toLowerAscii(item.roleRestriction);
        if (lowRole != "universal" && parseTacticRole(lowRole) == TacticRole::Unknown) {
            report.errors.push_back("strategic_items['" + itemId + "']: role_restriction invalida '" +
                                    item.roleRestriction + "'.");
        }
        if (item.tierDescriptions.find("lr") == item.tierDescriptions.end()) {
            report.errors.push_back("strategic_items['" + itemId + "']: faltando tier 'lr'.");
        }
        if (!item.lrOnly) {
            for (const char* reqTier : {"brown", "purple", "ur"}) {
                if (item.tierDescriptions.find(reqTier) == item.tierDescriptions.end()) {
                    report.errors.push_back("strategic_items['" + itemId + "']: faltando tier '" +
                                            std::string(reqTier) + "'.");
                }
            }
        }
    }

    for (const auto& [charId, ps] : parsedSkills_) {
        if (characters_.find(charId) == characters_.end()) {
            report.errors.push_back("skills_parsed['" + charId + "']: personagem nao existe em characters.json.");
        }
        if (ps.activeSkill.ranks.size() != 3) {
            report.errors.push_back("skills_parsed['" + charId + "']: active_skill deve ter 3 ranks.");
        }
        for (const auto& rank : ps.activeSkill.ranks) {
            if (rank.multiplierMinPct > rank.multiplierMaxPct) {
                report.errors.push_back("skills_parsed['" + charId + "']: rank " +
                                        std::to_string(rank.stars) + " com multiplier_min_pct > multiplier_max_pct.");
            }
        }
    }

    {
        const auto& dmg = combatWeights_.damage;
        if (dmg.defMitigationK <= 0.0) {
            report.errors.push_back("combat_weights.damage.def_mitigation_k deve ser > 0.");
        }
        if (dmg.baseCritRate < 0.0 || dmg.baseCritRate > 1.0) {
            report.errors.push_back("combat_weights.damage.base_crit_rate deve estar em [0, 1].");
        }
        if (dmg.baseCritMult < 1.0) {
            report.errors.push_back("combat_weights.damage.base_crit_mult deve ser >= 1.0.");
        }
        if (dmg.varianceMin <= 0.0 || dmg.varianceMin > dmg.varianceMax) {
            report.errors.push_back("combat_weights.damage.variance_min/max invalidos.");
        }
        if (dmg.blockDamageMult < 0.0 || dmg.blockDamageMult > 1.0) {
            report.errors.push_back("combat_weights.damage.block_damage_mult deve estar em [0, 1].");
        }
        if (dmg.advantageMult <= 0.0 || dmg.disadvantageMult <= 0.0 || dmg.neutralMult <= 0.0) {
            report.errors.push_back("combat_weights.damage multiplicadores de atributo devem ser > 0.");
        }
        if (dmg.aoeDefaultMultFactor <= 0.0 || dmg.enemyUltimateMult <= 0.0 || dmg.minDamageFloor <= 0.0) {
            report.errors.push_back("combat_weights.damage fatores auxiliares devem ser > 0.");
        }
        for (std::size_t i = 0; i < dmg.fallbackSkillMultByStar.size(); ++i) {
            if (dmg.fallbackSkillMultByStar[i] <= 0.0) {
                report.errors.push_back("combat_weights.damage.fallback_skill_mult_by_star[" +
                                        std::to_string(i) + "] deve ser > 0.");
            }
        }

        const auto& en = combatWeights_.energy;
        if (en.energyOnCardPlay < 0.0 || en.energyOnNaturalMerge < 0.0 || en.energyOnHitTaken < 0.0 ||
            en.energyCard1Star < 0.0 || en.energyCard2Star < 0.0 || en.energyCard3Star < 0.0) {
            report.errors.push_back("combat_weights.energy valores nao podem ser negativos.");
        }

        const auto& mech = combatWeights_.mechanics;
        if (mech.weakThresholdDefault <= 0 || mech.weakStunTurns <= 0) {
            report.errors.push_back("combat_weights.mechanics.weak_threshold_default e weak_stun_turns devem ser > 0.");
        }
        if (mech.vulnerableDefaultPct < 0.0 || mech.incapacitateBonusDmgPct < 0.0 ||
            mech.shieldBreakBonusDmgPct < 0.0 || mech.shieldTurnEndWeakCleanse < 0) {
            report.errors.push_back("combat_weights.mechanics valores nao podem ser negativos.");
        }

        if (combatWeights_.modeMultipliers.find("default") == combatWeights_.modeMultipliers.end()) {
            report.errors.push_back("combat_weights.mode_multipliers deve conter a chave 'default'.");
        }
        for (const auto& [mId, mm] : combatWeights_.modeMultipliers) {
            if (mm.allyDmgMult <= 0.0 || mm.enemyDmgMult <= 0.0 || mm.enemyDmgTakenMult <= 0.0) {
                report.errors.push_back("combat_weights.mode_multipliers['" + mId + "']: multiplicadores devem ser > 0.");
            }
        }
    }

    return report;
}

ModeDamageMultiplier CombatWeightsConfig::getModeMultiplier(const std::string& modeId) const {
    if (!modeId.empty()) {
        const auto it = modeMultipliers.find(modeId);
        if (it != modeMultipliers.end()) {
            return it->second;
        }
    }
    const auto defIt = modeMultipliers.find("default");
    if (defIt != modeMultipliers.end()) {
        return defIt->second;
    }
    return ModeDamageMultiplier{};
}

ModeExecutionType KnowledgeBase::parseModeExecutionType(const std::string& value) {
    const std::string low = toLowerAscii(value);
    if (low == "suggest_only") return ModeExecutionType::SuggestOnly;
    if (low == "build_and_skip") return ModeExecutionType::BuildAndSkip;
    if (low == "tactical_current") return ModeExecutionType::TacticalCurrent;
    if (low == "full_tactical") return ModeExecutionType::FullTactical;
    if (low == "suggest_or_full") return ModeExecutionType::SuggestOrFull;
    return ModeExecutionType::Unknown;
}

const CharacterDef* KnowledgeBase::findCharacter(const std::string& id) const {
    const auto it = characters_.find(id);
    return (it != characters_.end()) ? &it->second : nullptr;
}

const SupremeSkillDef* KnowledgeBase::findSupremeSkill(const std::string& id) const {
    const auto it = supremeSkills_.find(id);
    return (it != supremeSkills_.end()) ? &it->second : nullptr;
}

const PotentialSetDef* KnowledgeBase::findPotentialSet(const std::string& id) const {
    const auto it = systems_.potentialSets.find(id);
    return (it != systems_.potentialSets.end()) ? &it->second : nullptr;
}

const ModeConfig* KnowledgeBase::findMode(const std::string& id) const {
    const auto it = modes_.find(id);
    return (it != modes_.end()) ? &it->second : nullptr;
}

const StrategicItemDef* KnowledgeBase::findStrategicItem(const std::string& id) const {
    const auto it = strategicItems_.items.find(id);
    return (it != strategicItems_.items.end()) ? &it->second : nullptr;
}

const SpecialCellDef* KnowledgeBase::findSpecialCell(const std::string& id) const {
    const auto it = specialCells_.find(id);
    return (it != specialCells_.end()) ? &it->second : nullptr;
}

const ParsedCharacterSkillsDef* KnowledgeBase::findParsedSkills(const std::string& characterId) const {
    const auto it = parsedSkills_.find(characterId);
    return (it != parsedSkills_.end()) ? &it->second : nullptr;
}

double KnowledgeBase::getAttributeMultiplier(AttributeId attacker, AttributeId defender) const {
    const auto it = attributes_.rules.find(attacker);
    if (it == attributes_.rules.end()) {
        return 1.0;
    }
    const auto& rule = it->second;
    if (std::find(rule.beats.begin(), rule.beats.end(), defender) != rule.beats.end()) {
        return attributes_.advantageMultiplier;
    }
    if (std::find(rule.weakTo.begin(), rule.weakTo.end(), defender) != rule.weakTo.end()) {
        return attributes_.disadvantageMultiplier;
    }
    return 1.0;
}

}