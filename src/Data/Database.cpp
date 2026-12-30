// Reading data/*.json. nlohmann::json stays in this file: the public headers only have the structs.

#include "Ascension/Data/Database.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <utility>

#include "Ascension/Data/Talk.h"

#include <nlohmann/json.hpp>

#include "Emerald/Core/Log.h"
#include "Emerald/Input/InputBindings.h"

namespace Ascension {

namespace {

using Json = nlohmann::json;
using FileTime = std::optional<std::filesystem::file_time_type>;

constexpr const char* kFileNames[] = {
    "stats.json",    "effects.json", "schools.json",   "skills.json",
    "statuses.json", "classes.json", "titles.json",    "enemies.json",
    "encounters.json", "items.json",  "shop.json",      "combat.json",
    "progress.json", "rarities.json", "tiles.json",     "danger.json",
    "walk.json",     "movers.json",   "input.json",     "prompts.json",
    "battle_ui.json", "shop_ui.json",
};

// Dev builds read the source assets/icons when that sheet is there. A packaged build, where the
// source path is not on disk, reads assets/icons next to the data directory.
std::filesystem::path IconSheetFor(const std::filesystem::path& dataDirectory)
{
#ifdef ASCENSION_ASSETS_DIR
    const std::filesystem::path source =
        std::filesystem::path(ASCENSION_ASSETS_DIR) / "icons" / "icons_sheet.json";
    std::error_code missing;
    if (std::filesystem::is_regular_file(source, missing))
        return source;
#endif
    return dataDirectory.parent_path() / "assets" / "icons" / "icons_sheet.json";
}

std::filesystem::path AssetsRoot(const std::filesystem::path& dataDirectory)
{
#ifdef ASCENSION_ASSETS_DIR
    const std::filesystem::path source{ASCENSION_ASSETS_DIR};
    std::error_code missing;
    if (std::filesystem::is_directory(source, missing))
        return source;
#endif
    return dataDirectory.parent_path() / "assets";
}

constexpr i32 kMinLevel = 1;
constexpr i32 kMaxLevel = 99;

bool IsId(std::string_view id)
{
    if (id.empty() || !((id[0] >= 'a' && id[0] <= 'z') || (id[0] >= 'A' && id[0] <= 'Z')))
        return false;
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_'))
            return false;
    }
    return true;
}

std::string Quote(std::string_view text)
{
    return "'" + std::string(text) + "'";
}

// "classes.json: class 'berserker': skill 'smash' does not exist"
std::string Err(std::string_view file, std::string_view where, std::string_view message)
{
    std::string out(file);
    if (!where.empty()) {
        out += ": ";
        out += where;
    }
    out += ": ";
    out += message;
    return out;
}

void LogMessage(const std::string& message, bool failure)
{
    if (!Emerald::Log::Client())
        return;
    if (failure)
        EM_ERROR("{}", message);
    else
        EM_INFO("{}", message);
}

FileTime ReadStamp(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::exists(path, error) || error)
        return std::nullopt;
    const auto time = std::filesystem::last_write_time(path, error);
    if (error)
        return std::nullopt;
    return time;
}

bool ReadText(const std::filesystem::path& path, std::string& out, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "could not be read";
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (!out.empty() && static_cast<unsigned char>(out[0]) == 0xEF) {
        // A UTF-8 BOM from a Windows editor. The rest of the file is the JSON.
        if (out.size() >= 3 && static_cast<unsigned char>(out[1]) == 0xBB &&
            static_cast<unsigned char>(out[2]) == 0xBF)
            out.erase(0, 3);
    }
    return true;
}

bool ParseRoot(std::string_view text, Json& root, std::string& error)
{
    root = Json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        error = "not valid JSON";
        return false;
    }
    if (!root.is_object()) {
        error = "the file must be a JSON object";
        return false;
    }
    return true;
}

// Rejects keys that are not in `allowed`, so a typo ("strenght") is an error instead of a
// silently ignored field.
bool AllowKeys(const Json& object, std::initializer_list<const char*> allowed, std::string& unknown)
{
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (const char* key : allowed) {
            if (it.key() == key)
                known = true;
        }
        if (!known) {
            unknown = it.key();
            return false;
        }
    }
    return true;
}

bool RequireString(const Json& object, const char* key, std::string& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end()) {
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!it->is_string()) {
        error = std::string("'") + key + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    if (out.empty()) {
        error = std::string("'") + key + "' must not be empty";
        return false;
    }
    return true;
}

bool OptionalString(const Json& object, const char* key, std::string& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_string()) {
        error = std::string("'") + key + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    if (out.empty()) {
        error = std::string("'") + key + "' must not be empty";
        return false;
    }
    return true;
}

bool ReadInt(const Json& value, i32 min, i32 max, i32& out, std::string& error)
{
    if (!value.is_number_integer()) {
        error = "must be an integer";
        return false;
    }
    const i64 number = value.get<i64>();
    if (number < min || number > max) {
        error = "must be between " + std::to_string(min) + " and " + std::to_string(max);
        return false;
    }
    out = static_cast<i32>(number);
    return true;
}

// A JSON number stored as thousandths. 1 is 1000, 0.25 is 250. Integers and fractions
// both work. The range is on the thousandths value.
bool RequireThousandths(const Json& object, const char* key, i32 min, i32 max, i32& out,
                        std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end()) {
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!it->is_number()) {
        error = std::string("'") + key + "' must be a number";
        return false;
    }
    const double number = it->get<double>();
    if (!std::isfinite(number)) {
        error = std::string("'") + key + "' must be a number";
        return false;
    }
    const long long milli = std::llround(number * 1000.0);
    if (milli < min || milli > max) {
        error = std::string("'") + key + "' is out of range";
        return false;
    }
    out = static_cast<i32>(milli);
    return true;
}

bool RequireInt(const Json& object, const char* key, i32 min, i32 max, i32& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end()) {
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!ReadInt(*it, min, max, out, error)) {
        error = std::string("'") + key + "' " + error;
        return false;
    }
    return true;
}

// Missing key leaves `out` unchanged and succeeds. A present value must be an integer in range.
bool OptionalInt(const Json& object, const char* key, i32 min, i32 max, i32& out,
                 std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!ReadInt(*it, min, max, out, error)) {
        error = std::string("'") + key + "' " + error;
        return false;
    }
    return true;
}

// Missing key leaves `out` empty. A present value must be an id.
bool OptionalId(const Json& object, const char* key, std::string& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_string()) {
        error = std::string("'") + key + "' must be text";
        return false;
    }
    out = it->get<std::string>();
    if (!IsId(out)) {
        error = std::string("'") + key + "' must be an id";
        return false;
    }
    return true;
}

// Missing key leaves `out` unchanged. A present value must be true or false.
bool OptionalBool(const Json& object, const char* key, bool& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_boolean()) {
        error = std::string("'") + key + "' must be true or false";
        return false;
    }
    out = it->get<bool>();
    return true;
}

bool Absent(const Json& object, const char* key, const std::string& where, std::string& error)
{
    if (!object.contains(key))
        return true;
    error = where + " does not use '" + key + "'";
    return false;
}

// A stat object. `requireAll` means every kStatIds key must be present (a class's level-1 stats).
// Otherwise a missing key is zero (a bonus). Unknown keys and non-integers always fail.
bool ReadStatBlock(const Json& object, bool requireAll, StatBlock& out, std::string& error)
{
    if (!object.is_object()) {
        error = "must be an object of stat ids";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(object,
                   {"strength", "intellect", "stamina", "defense", "agility", "will"}, unknown)) {
        error = "unknown stat " + Quote(unknown);
        return false;
    }
    out = {};
    for (const std::string_view id : kStatIds) {
        const auto it = object.find(std::string(id));
        if (it == object.end()) {
            if (requireAll) {
                error = "missing stat " + Quote(id);
                return false;
            }
            continue;
        }
        i32 value = 0;
        if (!ReadInt(*it, -999, 9999, value, error)) {
            error = std::string(id) + " " + error;
            return false;
        }
        out.Set(id, value);
    }
    return true;
}

bool ReadIdList(const Json& object, const char* key, std::vector<std::string>& out,
                std::string& error, bool allowDuplicates = false)
{
    const auto it = object.find(key);
    if (it == object.end()) {
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!it->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    out.clear();
    for (const Json& entry : *it) {
        if (!entry.is_string()) {
            error = std::string("'") + key + "' entries must be strings";
            return false;
        }
        const std::string id = entry.get<std::string>();
        if (!IsId(id)) {
            error = Quote(id) + " is not an id (letters, digits and _, starting with a letter)";
            return false;
        }
        if (!allowDuplicates) {
            for (const std::string& existing : out) {
                if (existing == id) {
                    error = Quote(id) + " is listed twice";
                    return false;
                }
            }
        }
        out.push_back(id);
    }
    return true;
}

struct Parsed {
    std::vector<StatDef> Stats;
    std::vector<EffectDef> Effects;
    std::vector<SchoolDef> Schools;
    std::vector<SkillDef> Skills;
    std::vector<StatusDef> Statuses;
    std::vector<ClassDef> Classes;
    std::vector<TitleDef> Titles;
    TitleLabels Sheet;
    SystemRules System;
    std::vector<EnemyDef> Enemies;
    std::vector<EncounterDef> Encounters;
    std::vector<ItemDef> Items;
    std::vector<RarityDef> Rarities;
    std::vector<IconDef> Icons;
    ShopDef Shop;
    std::vector<DialogueDef> Dialogues;
    std::vector<TileDef> Tiles;
    std::vector<MapDef> Maps;
    std::vector<MoverDef> Movers;
    CombatRules Rules;
    ProgressRules Progress;
    WalkRules Walk;
    DangerRules Danger;
    ControlRules Controls;
    PromptRules Prompts;
    BattleUi BattleScreen;
    ShopUi ShopScreen;
    std::filesystem::path Directory;
    std::vector<std::string> HigherFields;
    std::vector<std::string> LowerFields;
};

// Numeric fields a tune may set. The direction is not stored here: effects.json "better"
// names it once per field, and a tunable numeric field with no direction is rejected.
// Non-numeric tune fields (target, stat, scaling, status) are absent on purpose. When two
// sources grant one skill, those keep the earliest source.
struct EffectNumber {
    const char* Name;
    std::optional<i32> EffectDef::*Slot;
};

struct SkillNumber {
    const char* Name;
    i32 SkillDef::*Slot;
};

constexpr EffectNumber kEffectNumbers[] = {
    {"power", &EffectDef::Power}, {"amount", &EffectDef::Amount}, {"percent", &EffectDef::Percent},
    {"per", &EffectDef::Per},     {"max", &EffectDef::Max},       {"turns", &EffectDef::Turns},
    {"every", &EffectDef::Every},
};

constexpr SkillNumber kSkillNumbers[] = {
    {"focusCost", &SkillDef::FocusCost},
};

bool DirectionOf(const std::vector<std::string>& higher, const std::vector<std::string>& lower,
                 std::string_view field, bool& higherWins)
{
    for (const std::string& name : higher) {
        if (name == field) {
            higherWins = true;
            return true;
        }
    }
    for (const std::string& name : lower) {
        if (name == field) {
            higherWins = false;
            return true;
        }
    }
    return false;
}

bool IncomingWins(i32 incoming, i32 heldValue, bool higher)
{
    if (higher)
        return incoming > heldValue;
    return incoming < heldValue;
}

void MergeEffects(EffectDef& destination, const EffectDef& incoming,
                  const std::vector<std::string>& higher, const std::vector<std::string>& lower)
{
    for (const EffectNumber& field : kEffectNumbers) {
        std::optional<i32>& slot = destination.*(field.Slot);
        const std::optional<i32>& next = incoming.*(field.Slot);
        if (!slot.has_value() || !next.has_value())
            continue;
        bool higherWins = false;
        if (!DirectionOf(higher, lower, field.Name, higherWins))
            continue;
        if (IncomingWins(*next, *slot, higherWins))
            slot = *next;
    }
}

// Numeric fields take the better value. Everything else (name, target, school, stat, scaling,
// status, windup) stays on `held`, which is the earliest source.
void MergeSkill(SkillDef& held, const SkillDef& incoming, const std::vector<std::string>& higher,
                const std::vector<std::string>& lower)
{
    for (EffectDef& destination : held.Effects) {
        const EffectDef* incomingEffect = nullptr;
        for (const EffectDef& candidate : incoming.Effects) {
            if (candidate.Id == destination.Id)
                incomingEffect = &candidate;
        }
        if (incomingEffect != nullptr)
            MergeEffects(destination, *incomingEffect, higher, lower);
    }
    for (const SkillNumber& field : kSkillNumbers) {
        i32& slot = held.*(field.Slot);
        const i32 next = incoming.*(field.Slot);
        bool higherWins = false;
        if (!DirectionOf(higher, lower, field.Name, higherWins))
            continue;
        if (IncomingWins(next, slot, higherWins))
            slot = next;
    }
}

void PushOrigin(HeroGrant& held, GrantSource source, const std::string& sourceId)
{
    for (const GrantOrigin& origin : held.Origins) {
        if (origin.Source == source && origin.Id == sourceId)
            return;
    }
    GrantOrigin origin;
    origin.Source = source;
    origin.Id = sourceId;
    held.Origins.push_back(std::move(origin));
}

bool ParseAim(std::string_view text, EffectAim& out)
{
    if (text == "self")
        out = EffectAim::Self;
    else if (text == "target")
        out = EffectAim::Target;
    else if (text == "allEnemies")
        out = EffectAim::AllEnemies;
    else if (text == "randomEnemy")
        out = EffectAim::RandomEnemy;
    else if (text == "lowestHpAlly")
        out = EffectAim::LowestHpAlly;
    else
        return false;
    return true;
}

template <typename T> const T* FindId(const std::vector<T>& items, std::string_view id)
{
    for (const T& item : items) {
        if (item.Id == id)
            return &item;
    }
    return nullptr;
}

template <typename T> const T* FindId(std::span<const T> items, std::string_view id)
{
    for (const T& item : items) {
        if (item.Id == id)
            return &item;
    }
    return nullptr;
}

bool LoadStats(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("stats");
    if (list == root.end() || !list->is_array()) {
        error = "'stats' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "stat entries must be objects";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"id", "name", "short", "description"}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        StatDef stat;
        if (!RequireString(entry, "id", stat.Id, error) ||
            !RequireString(entry, "name", stat.Name, error) ||
            !RequireString(entry, "description", stat.Description, error))
            return false;
        if (!OptionalString(entry, "short", stat.Short, error))
            return false;
        if (!IsId(stat.Id)) {
            error =
                "id " + Quote(stat.Id) + " must be letters, digits and _, starting with a letter";
            return false;
        }
        bool known = false;
        for (const std::string_view id : kStatIds) {
            if (id == stat.Id)
                known = true;
        }
        if (!known) {
            error = "unknown stat " + Quote(stat.Id) +
                    " (the stats are strength, intellect, stamina, defense, agility, will)";
            return false;
        }
        if (FindId(parsed.Stats, stat.Id) != nullptr) {
            error = "stat " + Quote(stat.Id) + " is listed twice";
            return false;
        }
        parsed.Stats.push_back(std::move(stat));
    }
    if (parsed.Stats.size() != kStatIds.size()) {
        error = "stats must list strength, intellect, stamina, defense, agility and will";
        return false;
    }
    // Canonical order, so the screen does not jump when the file is reordered.
    std::vector<StatDef> ordered;
    ordered.reserve(kStatIds.size());
    for (const std::string_view id : kStatIds)
        ordered.push_back(*FindId(parsed.Stats, id));
    parsed.Stats = std::move(ordered);
    return true;
}

bool ParseTrigger(std::string_view text, EffectTrigger& out)
{
    if (text == "always")
        out = EffectTrigger::Always;
    else if (text == "onUse")
        out = EffectTrigger::OnUse;
    else if (text == "onHit")
        out = EffectTrigger::OnHit;
    else if (text == "onBlock")
        out = EffectTrigger::OnBlock;
    else if (text == "onTurnStart")
        out = EffectTrigger::OnTurnStart;
    else if (text == "onDamaged")
        out = EffectTrigger::OnDamaged;
    else
        return false;
    return true;
}

bool ParseOp(std::string_view text, EffectOp& out)
{
    if (text == "damage")
        out = EffectOp::Damage;
    else if (text == "heal")
        out = EffectOp::Heal;
    else if (text == "guard")
        out = EffectOp::Guard;
    else if (text == "reflect")
        out = EffectOp::Reflect;
    else if (text == "empower")
        out = EffectOp::Empower;
    else if (text == "harden")
        out = EffectOp::Harden;
    else if (text == "stat")
        out = EffectOp::Stat;
    else if (text == "statPerMissingHp")
        out = EffectOp::StatPerMissingHp;
    else if (text == "grantFocus")
        out = EffectOp::GrantFocus;
    else if (text == "grantMana")
        out = EffectOp::GrantMana;
    else if (text == "applyStatus")
        out = EffectOp::ApplyStatus;
    else if (text == "stunIfWindingUp")
        out = EffectOp::StunIfWindingUp;
    else
        return false;
    return true;
}

bool TriggerAllows(EffectTrigger trigger, EffectOp op)
{
    if (op == EffectOp::Stat || op == EffectOp::StatPerMissingHp)
        return trigger == EffectTrigger::Always;
    if (op == EffectOp::Damage || op == EffectOp::Guard || op == EffectOp::Reflect ||
        op == EffectOp::Empower || op == EffectOp::Harden)
        return trigger == EffectTrigger::OnUse;
    if (op == EffectOp::Heal)
        return trigger == EffectTrigger::OnUse || trigger == EffectTrigger::OnTurnStart;
    if (op == EffectOp::GrantFocus || op == EffectOp::GrantMana)
        return trigger == EffectTrigger::OnUse || trigger == EffectTrigger::OnBlock ||
               trigger == EffectTrigger::OnTurnStart || trigger == EffectTrigger::OnDamaged;
    if (op == EffectOp::ApplyStatus)
        return trigger == EffectTrigger::OnUse || trigger == EffectTrigger::OnHit ||
               trigger == EffectTrigger::OnDamaged;
    return trigger == EffectTrigger::OnHit;
}

// Fields a fight actually reads for this pair. A field some other pair uses is still rejected
// here: onTurnStart heal ignores scaling, and onDamaged applyStatus ignores every.
bool FieldUsed(EffectTrigger trigger, EffectOp op, std::string_view key)
{
    if (key == "ifTargetHas" || key == "consume")
        return trigger == EffectTrigger::OnUse && op == EffectOp::Damage;
    if (trigger == EffectTrigger::Always && op == EffectOp::Stat)
        return key == "stat" || key == "amount";
    if (trigger == EffectTrigger::Always && op == EffectOp::StatPerMissingHp)
        return key == "stat" || key == "amount" || key == "per" || key == "max";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Damage)
        return key == "power" || key == "scaling" || key == "target";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Heal)
        return key == "power" || key == "scaling" || key == "target";
    if (trigger == EffectTrigger::OnTurnStart && op == EffectOp::Heal)
        return key == "power";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Guard)
        return key == "amount";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Reflect)
        return key == "percent" || key == "power" || key == "scaling";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Empower)
        return key == "amount";
    if (trigger == EffectTrigger::OnUse && op == EffectOp::Harden)
        return key == "amount" || key == "turns";
    if ((op == EffectOp::GrantFocus || op == EffectOp::GrantMana) &&
        (trigger == EffectTrigger::OnUse || trigger == EffectTrigger::OnBlock ||
         trigger == EffectTrigger::OnTurnStart || trigger == EffectTrigger::OnDamaged))
        return key == "amount";
    if (op == EffectOp::ApplyStatus &&
        (trigger == EffectTrigger::OnUse || trigger == EffectTrigger::OnHit))
        return key == "status" || key == "every" || key == "target";
    if (trigger == EffectTrigger::OnDamaged && op == EffectOp::ApplyStatus)
        return key == "status" || key == "target";
    if (trigger == EffectTrigger::OnHit && op == EffectOp::StunIfWindingUp)
        return key == "status" || key == "target";
    return false;
}

bool EffectKeysOk(const Json& object, EffectTrigger trigger, EffectOp op, std::string& unknown)
{
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key() == "id" || it.key() == "trigger" || it.key() == "op")
            continue;
        if (!FieldUsed(trigger, op, it.key())) {
            unknown = it.key();
            return false;
        }
    }
    return true;
}

bool KnownEffectField(std::string_view key)
{
    return key == "power" || key == "amount" || key == "percent" || key == "per" || key == "max" ||
           key == "turns" || key == "every" || key == "stat" || key == "scaling" ||
           key == "status" || key == "target";
}

bool HasEffectField(const EffectDef& effect, std::string_view key)
{
    if (key == "power")
        return effect.Power.has_value();
    if (key == "amount")
        return effect.Amount.has_value();
    if (key == "percent")
        return effect.Percent.has_value();
    if (key == "per")
        return effect.Per.has_value();
    if (key == "max")
        return effect.Max.has_value();
    if (key == "turns")
        return effect.Turns.has_value();
    if (key == "every")
        return effect.Every.has_value();
    if (key == "stat")
        return effect.Stat.has_value();
    if (key == "scaling")
        return effect.Scaling.has_value();
    if (key == "target")
        return effect.Aim.has_value();
    return key == "status" && effect.Status.has_value();
}

bool FieldBounds(EffectOp op, std::string_view key, i32& min, i32& max)
{
    if (key == "power") {
        min = 0;
        max = 9999;
        return true;
    }
    if (key == "amount") {
        if (op == EffectOp::Stat) {
            min = -999;
            max = 999;
        } else if (op == EffectOp::Guard) {
            min = 0;
            max = 100;
        } else if (op == EffectOp::GrantFocus || op == EffectOp::GrantMana ||
                   op == EffectOp::StatPerMissingHp) {
            min = 0;
            max = 99;
        } else if (op == EffectOp::Harden) {
            min = 0;
            max = 999;
        } else {
            min = 0;
            max = 9999;
        }
        return true;
    }
    if (key == "percent") {
        min = 0;
        max = 100;
        return true;
    }
    if (key == "per") {
        min = 1;
        max = 100;
        return true;
    }
    if (key == "max") {
        min = 0;
        max = 99;
        return true;
    }
    if (key == "turns") {
        min = 1;
        max = 99;
        return true;
    }
    if (key == "every") {
        min = 1;
        max = 99;
        return true;
    }
    return false;
}

bool AssignEffectField(EffectDef& effect, const std::string& key, const Json& fieldValue,
                       std::string& error)
{
    if (key == "consume") {
        if (!fieldValue.is_boolean()) {
            error = "'consume' must be true or false";
            return false;
        }
        effect.Consume = fieldValue.get<bool>();
        return true;
    }
    if (key == "ifTargetHas") {
        if (!fieldValue.is_string()) {
            error = "'ifTargetHas' must be a status id";
            return false;
        }
        const std::string text = fieldValue.get<std::string>();
        if (!IsId(text)) {
            error = "'ifTargetHas' must be a status id";
            return false;
        }
        effect.IfTargetHas = text;
        return true;
    }
    if (key == "stat" || key == "scaling" || key == "status") {
        if (!fieldValue.is_string()) {
            error = "'" + key + "' must be text";
            return false;
        }
        const std::string text = fieldValue.get<std::string>();
        if (key == "status") {
            if (!IsId(text)) {
                error = "'status' must be an id";
                return false;
            }
            effect.Status = text;
            return true;
        }
        if (FindStatValue(StatBlock{}, text) == nullptr) {
            error = "'" + key + "' " + Quote(text) + " does not exist";
            return false;
        }
        if (key == "stat")
            effect.Stat = text;
        else
            effect.Scaling = text;
        return true;
    }
    if (key == "target") {
        if (!fieldValue.is_string()) {
            error = "'target' must be text";
            return false;
        }
        const std::string text = fieldValue.get<std::string>();
        EffectAim aim = EffectAim::Target;
        if (!ParseAim(text, aim)) {
            error = "'target' must be \"self\", \"target\", \"allEnemies\", \"randomEnemy\" "
                    "or \"lowestHpAlly\"";
            return false;
        }
        effect.Aim = aim;
        return true;
    }
    i32 min = 0;
    i32 max = 0;
    if (!FieldBounds(effect.Op, key, min, max)) {
        error = "unknown field " + Quote(key);
        return false;
    }
    i32 number = 0;
    std::string why;
    if (!ReadInt(fieldValue, min, max, number, why)) {
        if (effect.Op == EffectOp::Guard && key == "amount")
            error = "'amount' for a guard must be between 0 and 100";
        else
            error = "'" + key + "' " + why;
        return false;
    }
    if (key == "power")
        effect.Power = number;
    else if (key == "amount")
        effect.Amount = number;
    else if (key == "percent")
        effect.Percent = number;
    else if (key == "per")
        effect.Per = number;
    else if (key == "max")
        effect.Max = number;
    else if (key == "turns")
        effect.Turns = number;
    else
        effect.Every = number;
    return true;
}

bool RequireEffectFields(const EffectDef& effect, std::string& error)
{
    if (effect.Consume && !effect.IfTargetHas.has_value()) {
        error = "'consume' needs 'ifTargetHas'";
        return false;
    }
    auto need = [&](bool present, const char* key) {
        if (present)
            return true;
        error = std::string("'") + key + "' is required";
        return false;
    };
    if (effect.Op == EffectOp::Stat)
        return need(effect.Stat.has_value(), "stat") && need(effect.Amount.has_value(), "amount");
    if (effect.Op == EffectOp::StatPerMissingHp)
        return need(effect.Stat.has_value(), "stat") && need(effect.Amount.has_value(), "amount") &&
               need(effect.Per.has_value(), "per") && need(effect.Max.has_value(), "max");
    if (effect.Op == EffectOp::GrantFocus || effect.Op == EffectOp::GrantMana ||
        effect.Op == EffectOp::Empower || effect.Op == EffectOp::Guard)
        return need(effect.Amount.has_value(), "amount");
    if (effect.Op == EffectOp::Damage || effect.Op == EffectOp::Heal)
        return need(effect.Power.has_value(), "power");
    if (effect.Op == EffectOp::Reflect)
        return need(effect.Percent.has_value(), "percent") &&
               need(effect.Power.has_value(), "power");
    if (effect.Op == EffectOp::Harden)
        return need(effect.Amount.has_value(), "amount") && need(effect.Turns.has_value(), "turns");
    return need(effect.Status.has_value(), "status");
}

// A complete effect object: the recipe in effects.json, or an inline effect on a skill.
bool ParseEffectBody(const Json& entry, EffectDef& effect, std::string& error)
{
    if (!entry.is_object()) {
        error = "effect entries must be objects";
        return false;
    }
    if (!RequireString(entry, "id", effect.Id, error))
        return false;
    if (!IsId(effect.Id)) {
        error = "id must be letters, digits and _, starting with a letter";
        return false;
    }
    std::string triggerText;
    std::string opText;
    if (!RequireString(entry, "trigger", triggerText, error))
        return false;
    if (!ParseTrigger(triggerText, effect.Trigger)) {
        error = "unknown trigger " + Quote(triggerText);
        return false;
    }
    if (!RequireString(entry, "op", opText, error))
        return false;
    if (!ParseOp(opText, effect.Op)) {
        error = "unknown op " + Quote(opText);
        return false;
    }
    if (!TriggerAllows(effect.Trigger, effect.Op)) {
        error = std::string("trigger ") + Quote(triggerText) + " does not use op " + Quote(opText);
        return false;
    }
    std::string unknown;
    if (!EffectKeysOk(entry, effect.Trigger, effect.Op, unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    for (auto it = entry.begin(); it != entry.end(); ++it) {
        if (it.key() == "id" || it.key() == "trigger" || it.key() == "op")
            continue;
        if (!AssignEffectField(effect, it.key(), it.value(), error))
            return false;
    }
    return RequireEffectFields(effect, error);
}

bool ReadSkillEffect(const Json& entry, const std::vector<EffectDef>& recipes, EffectDef& out,
                     std::string& error)
{
    if (!entry.is_object()) {
        error = "effect entries must be objects";
        return false;
    }
    if (entry.contains("recipe")) {
        std::string unknown;
        if (!AllowKeys(entry, {"id", "recipe"}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        std::string localId;
        std::string recipeId;
        if (!RequireString(entry, "id", localId, error) ||
            !RequireString(entry, "recipe", recipeId, error))
            return false;
        if (!IsId(localId)) {
            error = "'id' must be an id";
            return false;
        }
        const EffectDef* recipe = FindId(recipes, recipeId);
        if (recipe == nullptr) {
            error = "effect recipe " + Quote(recipeId) + " does not exist";
            return false;
        }
        out = *recipe;
        out.Id = localId;
        return true;
    }
    std::string why;
    if (!ParseEffectBody(entry, out, why)) {
        if (out.Id.empty())
            error = std::move(why);
        else
            error = "effect " + Quote(out.Id) + ": " + why;
        return false;
    }
    return true;
}

bool IsSkillTuneKey(std::string_view key)
{
    return key == "focusCost" || key == "target";
}

bool EffectNamed(const SkillDef& skill, std::string_view id)
{
    for (const EffectDef& effect : skill.Effects)
        if (effect.Id == id)
            return true;
    return false;
}

// focusCost and target sit on the skill. An effect that happens to use that id still wins,
// and the value is read as that effect's tune.
bool AssignSkillTune(SkillDef& skill, const std::string& key, const Json& value, std::string& error)
{
    if (key == "focusCost") {
        i32 cost = 0;
        std::string why;
        if (!ReadInt(value, 0, 99, cost, why)) {
            error = "'focusCost' " + why;
            return false;
        }
        skill.FocusCost = cost;
        return true;
    }
    if (skill.Kind != SkillKind::Active) {
        error = "tune field " + Quote(key) + " is not used on a passive";
        return false;
    }
    if (!value.is_string()) {
        error = "'target' must be text";
        return false;
    }
    const std::string text = value.get<std::string>();
    if (text == "self")
        skill.Target = SkillTarget::Self;
    else if (text == "enemy")
        skill.Target = SkillTarget::Enemy;
    else if (text == "allEnemies")
        skill.Target = SkillTarget::AllEnemies;
    else {
        error = "'target' must be \"self\", \"enemy\" or \"allEnemies\"";
        return false;
    }
    return true;
}

// Layer 2 (a skill) or layer 3 (a grant). Only fields the effect already has can be set.
// A key of focusCost or target, when no effect uses that id, sets the skill itself.
bool ApplyTune(SkillDef& skill, const Json& tune, std::string& error)
{
    if (!tune.is_object()) {
        error = "'tune' must be an object of effect ids";
        return false;
    }
    for (auto it = tune.begin(); it != tune.end(); ++it) {
        const std::string effectId = it.key();
        if (IsSkillTuneKey(effectId) && !EffectNamed(skill, effectId)) {
            if (!AssignSkillTune(skill, effectId, *it, error))
                return false;
            continue;
        }
        EffectDef* effect = nullptr;
        for (EffectDef& candidate : skill.Effects) {
            if (candidate.Id == effectId)
                effect = &candidate;
        }
        if (effect == nullptr) {
            error = "tune effect " + Quote(effectId) + " does not exist";
            return false;
        }
        if (!it->is_object()) {
            error = "tune effect " + Quote(effectId) + " must be an object";
            return false;
        }
        for (auto field = it->begin(); field != it->end(); ++field) {
            const std::string fieldName = field.key();
            if (!KnownEffectField(fieldName) || !HasEffectField(*effect, fieldName) ||
                !FieldUsed(effect->Trigger, effect->Op, fieldName)) {
                error = "tune effect " + Quote(effectId) + ": unknown field " + Quote(fieldName);
                return false;
            }
            std::string why;
            if (!AssignEffectField(*effect, fieldName, field.value(), why)) {
                error = "tune effect " + Quote(effectId) + ": " + why;
                return false;
            }
        }
    }
    return true;
}

bool IsSelfOp(EffectOp op)
{
    return op == EffectOp::Guard || op == EffectOp::Heal || op == EffectOp::Empower ||
           op == EffectOp::Reflect || op == EffectOp::Harden;
}

bool IsFoeOp(EffectOp op)
{
    return op == EffectOp::Damage || op == EffectOp::StunIfWindingUp;
}

bool HasOp(const SkillDef& skill, EffectOp op)
{
    for (const EffectDef& effect : skill.Effects)
        if (effect.Op == op)
            return true;
    return false;
}

bool CheckSkillShape(const SkillDef& skill, std::string& error)
{
    if (skill.Kind != SkillKind::Active)
        return true;
    bool selfOp = false;
    bool foeOp = false;
    for (const EffectDef& effect : skill.Effects) {
        if (IsSelfOp(effect.Op))
            selfOp = true;
        if (IsFoeOp(effect.Op))
            foeOp = true;
    }
    if (selfOp && foeOp) {
        error = "a skill cannot both guard itself and hit a foe";
        return false;
    }
    if (selfOp && skill.Target != SkillTarget::Self) {
        error = "'target' must be \"self\"";
        return false;
    }
    if (foeOp && skill.Target == SkillTarget::Self) {
        error = "'target' must be \"enemy\" or \"allEnemies\"";
        return false;
    }
    if (skill.Windup > 0 && !HasOp(skill, EffectOp::Damage)) {
        error = "'windup' needs a damage effect";
        return false;
    }
    return true;
}

bool ReadOneGrant(const Parsed& parsed, const Json& entry, SkillKind expected, bool checkKind,
                  SkillGrant& out, std::string& error)
{
    std::string skillId;
    const Json* tune = nullptr;
    if (entry.is_string()) {
        skillId = entry.get<std::string>();
        if (!IsId(skillId)) {
            error =
                Quote(skillId) + " is not an id (letters, digits and _, starting with a letter)";
            return false;
        }
    } else if (entry.is_object()) {
        std::string unknown;
        if (!AllowKeys(entry, {"skill", "tune"}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        if (!RequireString(entry, "skill", skillId, error))
            return false;
        if (!IsId(skillId)) {
            error = "'skill' must be an id";
            return false;
        }
        const auto found = entry.find("tune");
        if (found != entry.end()) {
            tune = &(*found);
            out.Tuned = true;
        }
    } else {
        error = "a grant must be a skill id or an object";
        return false;
    }
    const SkillDef* catalog = FindId(parsed.Skills, skillId);
    if (catalog == nullptr) {
        error = "skill " + Quote(skillId) + " does not exist";
        return false;
    }
    if (checkKind && catalog->Kind != expected) {
        error = "skill " + Quote(skillId) + " is " + ToString(catalog->Kind) + "; list it under " +
                (expected == SkillKind::Active ? "skills" : "passives");
        return false;
    }
    out.Id = catalog->Id;
    out.Resolved = *catalog;
    if (tune != nullptr && !ApplyTune(out.Resolved, *tune, error))
        return false;
    if (!CheckSkillShape(out.Resolved, error))
        return false;
    return true;
}

bool ReadGrantList(const Parsed& parsed, const Json& object, const char* key, SkillKind expected,
                   bool required, bool checkKind, std::vector<SkillGrant>& out, std::string& error)
{
    const auto list = object.find(key);
    if (list == object.end()) {
        if (!required)
            return true;
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!list->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    out.clear();
    for (const Json& grantEntry : *list) {
        SkillGrant grant;
        if (!ReadOneGrant(parsed, grantEntry, expected, checkKind, grant, error))
            return false;
        for (const SkillGrant& existing : out) {
            if (existing.Id == grant.Id) {
                error = Quote(grant.Id) + " is listed twice";
                return false;
            }
        }
        out.push_back(std::move(grant));
    }
    return true;
}

bool RequireDirection(const Json& table, const char* name, Parsed& parsed, std::string& error)
{
    const auto found = table.find(name);
    if (found == table.end()) {
        error = "tunable field " + Quote(name) + " has no better direction";
        return false;
    }
    if (!found->is_string()) {
        error = "tunable field " + Quote(name) + " better must be \"higher\" or \"lower\"";
        return false;
    }
    const std::string direction = found->get<std::string>();
    if (direction == "higher")
        parsed.HigherFields.emplace_back(name);
    else if (direction == "lower")
        parsed.LowerFields.emplace_back(name);
    else {
        error = "tunable field " + Quote(name) + " better must be \"higher\" or \"lower\"";
        return false;
    }
    return true;
}

bool KnownTunable(std::string_view name)
{
    for (const EffectNumber& field : kEffectNumbers) {
        if (name == field.Name)
            return true;
    }
    for (const SkillNumber& field : kSkillNumbers) {
        if (name == field.Name)
            return true;
    }
    return false;
}

// "better" is the only place a field is called higher or lower. Every numeric tune field
// has to be listed. A missing name is a load error, not a guess.
bool LoadBetter(const Json& root, Parsed& parsed, std::string& error)
{
    const auto table = root.find("better");
    if (table == root.end() || !table->is_object()) {
        error = "'better' must be an object of field directions";
        return false;
    }
    for (const EffectNumber& field : kEffectNumbers) {
        if (!RequireDirection(*table, field.Name, parsed, error))
            return false;
    }
    for (const SkillNumber& field : kSkillNumbers) {
        if (!RequireDirection(*table, field.Name, parsed, error))
            return false;
    }
    for (auto it = table->begin(); it != table->end(); ++it) {
        if (!KnownTunable(it.key())) {
            error = "unknown tunable field " + Quote(it.key());
            return false;
        }
    }
    return true;
}

bool LoadEffects(const Json& root, Parsed& parsed, std::string& error)
{
    if (!LoadBetter(root, parsed, error))
        return false;
    const auto list = root.find("effects");
    if (list == root.end() || !list->is_array()) {
        error = "'effects' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        EffectDef effect;
        std::string why;
        if (!ParseEffectBody(entry, effect, why)) {
            if (effect.Id.empty())
                error = std::move(why);
            else
                error = "effect " + Quote(effect.Id) + ": " + why;
            return false;
        }
        if (FindId(parsed.Effects, effect.Id) != nullptr) {
            error = "effect " + Quote(effect.Id) + ": there is another effect with this id";
            return false;
        }
        parsed.Effects.push_back(std::move(effect));
    }
    return true;
}

// schools.json. An empty list is no schools. A skill that sets school must name one of
// these. resource is the pool the spell spends: focus or mana. Anything else fails the
// load instead of inventing a third bar.
bool LoadSchools(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("schools");
    if (list == root.end() || !list->is_array()) {
        error = "'schools' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "school entries must be objects";
            return false;
        }
        SchoolDef school;
        if (!RequireString(entry, "id", school.Id, error))
            return false;
        const std::string where = "school " + Quote(school.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(school.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Schools, school.Id) != nullptr)
            return fail("there is another school with this id");
        std::string unknown;
        if (!AllowKeys(entry, {"id", "name", "resource"}, unknown))
            return fail("unknown field " + Quote(unknown));
        if (!RequireString(entry, "name", school.Name, error))
            return fail(error);
        if (!RequireString(entry, "resource", school.Resource, error))
            return fail(error);
        if (school.Resource != "focus" && school.Resource != "mana")
            return fail("'resource' must be \"focus\" or \"mana\"");
        parsed.Schools.push_back(std::move(school));
    }
    return true;
}

bool ReadTags(const Json& entry, std::vector<std::string>& tags, std::string& error);

bool LoadSkills(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("skills");
    if (list == root.end() || !list->is_array()) {
        error = "'skills' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "skill entries must be objects";
            return false;
        }
        SkillDef skill;
        if (!RequireString(entry, "id", skill.Id, error))
            return false;
        const std::string where = "skill " + Quote(skill.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(skill.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Skills, skill.Id) != nullptr)
            return fail("there is another skill with this id");

        std::string kind;
        if (!RequireString(entry, "kind", kind, error))
            return fail(error);
        if (kind == "active")
            skill.Kind = SkillKind::Active;
        else if (kind == "passive")
            skill.Kind = SkillKind::Passive;
        else
            return fail("'kind' must be \"active\" or \"passive\"");

        std::string unknown;
        if (skill.Kind == SkillKind::Active) {
            if (!AllowKeys(entry,
                           {"id", "name", "description", "kind", "target", "school", "focusCost",
                            "windup", "effects", "tune", "tags"},
                           unknown))
                return fail("unknown field " + Quote(unknown));
            std::string target;
            if (!RequireString(entry, "target", target, error))
                return fail(error);
            if (target == "self")
                skill.Target = SkillTarget::Self;
            else if (target == "enemy")
                skill.Target = SkillTarget::Enemy;
            else if (target == "allEnemies")
                skill.Target = SkillTarget::AllEnemies;
            else
                return fail("'target' must be \"self\", \"enemy\" or \"allEnemies\"");
            if (!RequireInt(entry, "focusCost", 0, 99, skill.FocusCost, error))
                return fail(error);
            if (!OptionalId(entry, "school", skill.School, error))
                return fail(error);
            if (!skill.School.empty() && FindId(parsed.Schools, skill.School) == nullptr)
                return fail("school " + Quote(skill.School) + " does not exist");
            if (!OptionalInt(entry, "windup", 1, 9, skill.Windup, error))
                return fail(error);
        } else if (!AllowKeys(entry,
                              {"id", "name", "description", "kind", "effects", "tune", "tags"},
                              unknown)) {
            return fail("unknown field " + Quote(unknown));
        }

        const auto effects = entry.find("effects");
        if (effects == entry.end() || !effects->is_array() || effects->empty())
            return fail("'effects' must list at least one effect");
        for (const Json& effectEntry : *effects) {
            EffectDef effect;
            std::string why;
            if (!ReadSkillEffect(effectEntry, parsed.Effects, effect, why))
                return fail(why);
            for (const EffectDef& existing : skill.Effects) {
                if (existing.Id == effect.Id)
                    return fail("effect " + Quote(effect.Id) + " is listed twice");
            }
            skill.Effects.push_back(std::move(effect));
        }
        const auto tune = entry.find("tune");
        if (tune != entry.end()) {
            std::string why;
            if (!ApplyTune(skill, *tune, why))
                return fail(why);
        }

        std::string shape;
        if (!CheckSkillShape(skill, shape))
            return fail(shape);
        if (!ReadTags(entry, skill.Tags, shape))
            return fail(shape);

        if (!RequireString(entry, "name", skill.Name, error) ||
            !RequireString(entry, "description", skill.Description, error))
            return fail(error);
        parsed.Skills.push_back(std::move(skill));
    }
    return true;
}

bool GrantsId(const std::vector<SkillGrant>& grants, std::string_view id)
{
    for (const SkillGrant& grant : grants) {
        if (grant.Id == id)
            return true;
    }
    return false;
}

bool OfferedBy(const std::vector<SkillPick>& picks, std::string_view id)
{
    for (const SkillPick& pick : picks) {
        if (GrantsId(pick.Options, id))
            return true;
    }
    return false;
}

// An option the class or its parent already grants must carry a tune, or keeping it adds
// nothing. The same skill id is not offered twice along the class chain.
bool CheckPickOptions(const ClassDef& klass, const ClassDef* parent, const std::string& where,
                      std::string& error)
{
    for (const SkillPick& pick : klass.Picks) {
        for (const SkillGrant& option : pick.Options) {
            const bool held = GrantsId(klass.Skills, option.Id) ||
                              (parent != nullptr && GrantsId(parent->Skills, option.Id));
            if (held && !option.Tuned) {
                error = where + ": pick at level " + std::to_string(pick.Level) + ": " +
                        Quote(option.Id) + " is already a class skill; give the option a tune";
                return false;
            }
            if (parent != nullptr && OfferedBy(parent->Picks, option.Id)) {
                error = where + ": pick at level " + std::to_string(pick.Level) + ": " +
                        Quote(option.Id) + " is offered by an earlier pick";
                return false;
            }
        }
    }
    return true;
}

// "picks": [{ "level": 6, "options": ["riposte", { "skill": "shield_wall", "tune": {...} }] }].
// Levels rise, and an evolution's picks come after its evolve level. Each pick offers two or
// three active grants. An id appears in one pick of this class only. The tune check against
// the parent waits for the whole file (CheckPickOptions), since the parent may come later.
bool ReadPicks(const Parsed& parsed, const Json& entry, ClassDef& klass, std::string& error)
{
    const auto list = entry.find("picks");
    if (list == entry.end())
        return true;
    if (!list->is_array()) {
        error = "'picks' must be a list";
        return false;
    }
    i32 lastLevel = klass.IsEvolution() ? klass.EvolveLevel : 1;
    for (const Json& pickEntry : *list) {
        if (!pickEntry.is_object()) {
            error = "a pick must be an object";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(pickEntry, {"level", "options"}, unknown)) {
            error = "pick: unknown field " + Quote(unknown);
            return false;
        }
        SkillPick pick;
        if (!RequireInt(pickEntry, "level", lastLevel + 1, kMaxLevel, pick.Level, error)) {
            error = "pick: " + error + " (picks rise in level, after the evolve level)";
            return false;
        }
        const std::string where = "pick at level " + std::to_string(pick.Level) + ": ";
        if (!ReadGrantList(parsed, pickEntry, "options", SkillKind::Active, true, true,
                           pick.Options, error)) {
            error = where + error;
            return false;
        }
        if (pick.Options.size() < 2 || pick.Options.size() > 3) {
            error = where + "'options' must list two or three skills";
            return false;
        }
        for (const SkillGrant& option : pick.Options) {
            if (OfferedBy(klass.Picks, option.Id)) {
                error = where + Quote(option.Id) + " is offered by an earlier pick";
                return false;
            }
        }
        lastLevel = pick.Level;
        klass.Picks.push_back(std::move(pick));
    }
    return true;
}

bool ReadDeed(const Json& object, DeedDef& deed, std::string& error, i32 depth = 0);

bool ReadDeedList(const Json& list, const char* key, std::vector<DeedDef>& parts, std::string& error,
                  i32 depth)
{
    if (!list.is_array() || list.empty()) {
        error = std::string("'") + key + "' must list a deed";
        return false;
    }
    for (const Json& entry : list) {
        DeedDef part;
        if (!ReadDeed(entry, part, error, depth + 1))
            return false;
        parts.push_back(std::move(part));
    }
    return true;
}

bool ReadDeed(const Json& object, DeedDef& deed, std::string& error, i32 depth)
{
    if (!object.is_object()) {
        error = "a deed must be an object";
        return false;
    }
    if (depth > 8) {
        error = "a deed is nested too deep";
        return false;
    }
    const bool all = object.contains("all");
    const bool any = object.contains("any");
    const bool neg = object.contains("not");
    if (all || any || neg) {
        if (static_cast<int>(all) + static_cast<int>(any) + static_cast<int>(neg) != 1) {
            error = "a deed is all, any, or not";
            return false;
        }
        const char* key = all ? "all" : any ? "any" : "not";
        std::string unknown;
        if (!AllowKeys(object, {key}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        if (neg) {
            if (!object["not"].is_object()) {
                error = "'not' must be a deed";
                return false;
            }
            deed.Op = DeedOp::Not;
            DeedDef part;
            if (!ReadDeed(object["not"], part, error, depth + 1))
                return false;
            deed.Parts.push_back(std::move(part));
            return true;
        }
        deed.Op = all ? DeedOp::All : DeedOp::Any;
        return ReadDeedList(object[key], key, deed.Parts, error, depth);
    }
    std::string unknown;
    if (!AllowKeys(object, {"on", "id", "tag", "atLeast", "equipped", "sum"}, unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    std::string on;
    if (!RequireString(object, "on", on, error))
        return false;
    if (on == "kill")
        deed.On = DeedOn::Kill;
    else if (on == "skill")
        deed.On = DeedOn::Skill;
    else if (on == "item")
        deed.On = DeedOn::Item;
    else if (on == "tag")
        deed.On = DeedOn::Tag;
    else if (on == "level")
        deed.On = DeedOn::Level;
    else if (on == "mark")
        deed.On = DeedOn::Mark;
    else if (on == "class")
        deed.On = DeedOn::Class;
    else if (on == "title")
        deed.On = DeedOn::Title;
    else {
        error = "'on' must be kill, skill, item, tag, level, mark, class, or title";
        return false;
    }
    if (!OptionalId(object, "id", deed.Id, error) || !OptionalId(object, "tag", deed.Tag, error))
        return false;
    if (!deed.Id.empty() && !IsId(deed.Id)) {
        error = "'id' must be an id";
        return false;
    }
    if (!deed.Tag.empty() && !IsId(deed.Tag)) {
        error = "'tag' must be an id";
        return false;
    }
    deed.AtLeast = 1;
    if (deed.On == DeedOn::Class || deed.On == DeedOn::Title) {
        if (!deed.Tag.empty() || object.contains("atLeast")) {
            error = "this deed has no tag or atLeast";
            return false;
        }
        if (deed.Id.empty()) {
            error = "the deed needs an id";
            return false;
        }
        if (deed.On == DeedOn::Class) {
            if (object.contains("equipped")) {
                error = "a class deed has no equipped";
                return false;
            }
            return true;
        }
        if (!OptionalBool(object, "equipped", deed.Worn, error))
            return false;
        return true;
    }
    if (object.contains("equipped")) {
        error = "equipped is only set on a title deed";
        return false;
    }
    if (!OptionalBool(object, "sum", deed.Sum, error))
        return false;
    if (!OptionalInt(object, "atLeast", 1, 999999, deed.AtLeast, error))
        return false;
    if (deed.On == DeedOn::Level) {
        if (!deed.Id.empty() || !deed.Tag.empty()) {
            error = "a level deed has no id or tag";
            return false;
        }
        return true;
    }
    if (deed.On == DeedOn::Tag) {
        if (deed.Tag.empty() || !deed.Id.empty()) {
            error = "a tag deed needs a tag and no id";
            return false;
        }
        return true;
    }
    if (deed.Id.empty() && deed.Tag.empty()) {
        error = "the deed needs an id or a tag";
        return false;
    }
    return true;
}

bool ReadTags(const Json& entry, std::vector<std::string>& tags, std::string& error)
{
    if (!entry.contains("tags"))
        return true;
    return ReadIdList(entry, "tags", tags, error);
}

void PushMark(SystemRules& rules, std::string kind, std::string tag)
{
    for (SystemMark& mark : rules.Marks) {
        if (mark.Kind != kind)
            continue;
        mark.Tag = std::move(tag);
        return;
    }
    SystemMark mark;
    mark.Kind = std::move(kind);
    mark.Tag = std::move(tag);
    rules.Marks.push_back(std::move(mark));
}

SystemRules DefaultSystemRules()
{
    SystemRules rules;
    const char* kinds[] = {"blocked",        "healed",         "heavy",          "status",
                           "fled",           "untouched",      "clutch",         "gold",
                           "step",           "region",         "finisher",       "defensive_win",
                           "afflicted_win",  "aggressive_win", "heavy_crush",
                           "marked_kill",    "cast_low"};
    for (const char* kind : kinds)
        PushMark(rules, kind, kind);
    return rules;
}

bool ReadSystem(const Json& object, SystemRules& rules, std::string& error)
{
    if (!object.is_object()) {
        error = "'system' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(object,
                   {"title", "skill", "meld", "observed", "evolution", "paths", "log", "empty",
                    "logKeep", "heavyAt", "heavyCrushPercent", "heavyPercent", "defendPercent",
                    "defendMin", "aggressiveTurns", "aggressiveHits", "clutchPercent", "marks"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (object.contains("title") && !RequireString(object, "title", rules.TitleNotice, error))
        return false;
    if (object.contains("skill") && !RequireString(object, "skill", rules.SkillNotice, error))
        return false;
    if (object.contains("meld") && !RequireString(object, "meld", rules.MeldNotice, error))
        return false;
    if (object.contains("observed") &&
        !RequireString(object, "observed", rules.ObservedHeader, error))
        return false;
    if (object.contains("evolution") &&
        !RequireString(object, "evolution", rules.ObservedFooter, error))
        return false;
    if (object.contains("paths") && !RequireString(object, "paths", rules.ObservedMany, error))
        return false;
    if (object.contains("log") && !RequireString(object, "log", rules.LogLabel, error))
        return false;
    if (object.contains("empty") && !RequireString(object, "empty", rules.LogEmpty, error))
        return false;
    i32 ignoredHeavyAt = 16;
    if (!OptionalInt(object, "logKeep", 1, 64, rules.LogKeep, error) ||
        !OptionalInt(object, "heavyAt", 1, 9999, ignoredHeavyAt, error) ||
        !OptionalInt(object, "heavyCrushPercent", 1, 100, rules.HeavyCrushPercent, error) ||
        !OptionalInt(object, "heavyPercent", 1, 100, rules.HeavyPercent, error) ||
        !OptionalInt(object, "defendPercent", 1, 100, rules.DefendPercent, error) ||
        !OptionalInt(object, "defendMin", 1, 9999, rules.DefendMin, error) ||
        !OptionalInt(object, "aggressiveTurns", 1, 99, rules.AggressiveTurns, error) ||
        !OptionalInt(object, "aggressiveHits", 1, 99, rules.AggressiveHits, error) ||
        !OptionalInt(object, "clutchPercent", 1, 100, rules.ClutchPercent, error))
        return false;
    if (!object.contains("marks"))
        return true;
    const Json& marks = object["marks"];
    if (!marks.is_object()) {
        error = "'marks' must be an object";
        return false;
    }
    for (auto it = marks.begin(); it != marks.end(); ++it) {
        const std::string kind = it.key();
        if (!IsId(kind)) {
            error = "a mark kind must be an id";
            return false;
        }
        if (!it->is_string()) {
            error = "mark " + Quote(kind) + " must be a tag";
            return false;
        }
        const std::string tag = it->get<std::string>();
        if (!IsId(tag)) {
            error = "mark " + Quote(kind) + " must be a tag";
            return false;
        }
        PushMark(rules, kind, tag);
    }
    return true;
}

bool ReadModifierObject(const Json& object, std::vector<Modifier>& mods, std::string& error)
{
    if (!object.is_object()) {
        error = "a bonus entry must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(object,
                   {"stat", "amount", "percent", "damagePercent", "against", "xpPercent",
                    "goldPercent", "dropPercent"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    std::string stat;
    std::string against;
    i32 amount = 0;
    i32 percent = 0;
    i32 damage = 0;
    i32 xp = 0;
    i32 gold = 0;
    i32 drop = 0;
    if (!OptionalId(object, "stat", stat, error) || !OptionalId(object, "against", against, error))
        return false;
    if (!stat.empty() && FindStatValue(StatBlock{}, stat) == nullptr) {
        error = "'stat' must be one of the six primaries";
        return false;
    }
    if (!against.empty() && !IsId(against)) {
        error = "'against' must be an id";
        return false;
    }
    if (!OptionalInt(object, "amount", 0, 99, amount, error) ||
        !OptionalInt(object, "percent", -90, 500, percent, error) ||
        !OptionalInt(object, "damagePercent", 0, 500, damage, error) ||
        !OptionalInt(object, "xpPercent", -90, 500, xp, error) ||
        !OptionalInt(object, "goldPercent", -90, 500, gold, error) ||
        !OptionalInt(object, "dropPercent", -90, 500, drop, error))
        return false;
    if (amount > 0 && stat.empty()) {
        error = "'amount' needs a stat";
        return false;
    }
    if (percent != 0 && stat.empty()) {
        error = "'percent' needs a stat";
        return false;
    }
    if (!stat.empty() && amount <= 0 && percent == 0) {
        error = "a stat bonus needs an amount or a percent";
        return false;
    }
    if (damage > 0 && against.empty()) {
        error = "damagePercent needs against";
        return false;
    }
    if (damage <= 0 && !against.empty()) {
        error = "'against' needs damagePercent";
        return false;
    }
    const usize before = mods.size();
    if (amount > 0) {
        Modifier mod;
        mod.Kind = ModKind::StatFlat;
        mod.Stat = stat;
        mod.Amount = amount;
        mods.push_back(std::move(mod));
    }
    if (percent != 0) {
        Modifier mod;
        mod.Kind = ModKind::StatPercent;
        mod.Stat = stat;
        mod.Amount = percent;
        mods.push_back(std::move(mod));
    }
    if (damage > 0) {
        Modifier mod;
        mod.Kind = ModKind::DamageTag;
        mod.Stat = against;
        mod.Amount = damage;
        mods.push_back(std::move(mod));
    }
    auto reward = [&](ModKind kind, i32 value) {
        if (value == 0)
            return;
        Modifier mod;
        mod.Kind = kind;
        mod.Amount = value;
        mods.push_back(std::move(mod));
    };
    reward(ModKind::XpPercent, xp);
    reward(ModKind::GoldPercent, gold);
    reward(ModKind::DropPercent, drop);
    if (mods.size() == before) {
        error = "a bonus needs a stat, damagePercent, or a reward percent";
        return false;
    }
    return true;
}

bool ReadBonus(const Json& bonus, std::vector<Modifier>& mods, std::string& error)
{
    if (bonus.is_array()) {
        if (bonus.empty()) {
            error = "'bonus' must list a modifier";
            return false;
        }
        for (const Json& entry : bonus) {
            if (!ReadModifierObject(entry, mods, error))
                return false;
        }
        return true;
    }
    if (!bonus.is_object()) {
        error = "'bonus' must be an object";
        return false;
    }
    return ReadModifierObject(bonus, mods, error);
}

bool LoadTitleLabels(const Json& root, TitleLabels& labels, std::string& error)
{
    const auto sheet = root.find("sheet");
    if (sheet == root.end() || !sheet->is_object()) {
        error = "'sheet' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*sheet,
                   {"equipped", "owned", "empty", "none", "open", "hint", "equipAsk", "unequipAsk",
                    "equippedNote", "unequippedNote", "worn", "held"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireString(*sheet, "equipped", labels.Equipped, error) ||
        !RequireString(*sheet, "owned", labels.Owned, error) ||
        !RequireString(*sheet, "empty", labels.Empty, error) ||
        !RequireString(*sheet, "none", labels.None, error) ||
        !RequireString(*sheet, "open", labels.Open, error) ||
        !RequireString(*sheet, "hint", labels.Hint, error) ||
        !RequireString(*sheet, "equipAsk", labels.EquipAsk, error) ||
        !RequireString(*sheet, "unequipAsk", labels.UnequipAsk, error) ||
        !RequireString(*sheet, "equippedNote", labels.EquippedNote, error) ||
        !RequireString(*sheet, "unequippedNote", labels.UnequippedNote, error) ||
        !RequireString(*sheet, "worn", labels.Worn, error) ||
        !RequireString(*sheet, "held", labels.Held, error))
        return false;
    return true;
}

bool LoadTitles(const Json& root, Parsed& parsed, std::string& error)
{
    parsed.System = DefaultSystemRules();
    if (root.contains("system")) {
        std::string why;
        if (!ReadSystem(root["system"], parsed.System, why)) {
            error = why;
            return false;
        }
    }
    if (!LoadTitleLabels(root, parsed.Sheet, error))
        return false;
    const auto list = root.find("titles");
    if (list == root.end() || !list->is_array()) {
        error = "'titles' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "title entries must be objects";
            return false;
        }
        TitleDef title;
        if (!RequireString(entry, "id", title.Id, error))
            return false;
        const std::string where = "title " + Quote(title.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(title.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Titles, title.Id) != nullptr)
            return fail("there is another title with this id");
        std::string unknown;
        if (!AllowKeys(entry, {"id", "name", "description", "deed", "bonus"}, unknown))
            return fail("unknown field " + Quote(unknown));
        if (!RequireString(entry, "name", title.Name, error) ||
            !RequireString(entry, "description", title.Description, error))
            return fail(error);
        const auto deed = entry.find("deed");
        if (deed == entry.end())
            return fail("'deed' is required");
        std::string why;
        if (!ReadDeed(*deed, title.Deed, why))
            return fail(why);
        const auto bonus = entry.find("bonus");
        if (bonus == entry.end())
            return fail("'bonus' is required");
        if (!ReadBonus(*bonus, title.Bonus, why))
            return fail(why);
        parsed.Titles.push_back(std::move(title));
    }
    return true;
}

bool LoadClasses(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("classes");
    if (list == root.end() || !list->is_array() || list->empty()) {
        error = "'classes' must be a list with at least one class";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "class entries must be objects";
            return false;
        }
        ClassDef klass;
        if (!RequireString(entry, "id", klass.Id, error))
            return false;
        const std::string where = "class " + Quote(klass.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(klass.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Classes, klass.Id) != nullptr)
            return fail("there is another class with this id");

        const bool evolution = entry.contains("evolvesFrom");
        const bool hasStats = entry.contains("stats");
        if (evolution && hasStats)
            return fail("a class is either a base (stats) or an evolution (evolvesFrom), not both");
        if (!evolution && !hasStats)
            return fail("needs stats, or evolvesFrom for an evolution");

        std::string unknown;
        if (evolution) {
            if (!AllowKeys(entry,
                           {"id", "name", "description", "evolvesFrom", "evolveLevel", "bonus",
                            "growth", "skills", "passives", "picks", "starter", "rarity", "offer",
                            "meld", "observed", "observedFallback", "observe", "systemSkills"},
                           unknown))
                return fail("unknown field " + Quote(unknown));
            if (!RequireString(entry, "evolvesFrom", klass.EvolvesFrom, error))
                return fail(error);
            if (!IsId(klass.EvolvesFrom))
                return fail("'evolvesFrom' must be a class id");
            if (!RequireInt(entry, "evolveLevel", 2, kMaxLevel, klass.EvolveLevel, error))
                return fail(error);
            const auto bonus = entry.find("bonus");
            if (bonus != entry.end()) {
                std::string why;
                if (!ReadStatBlock(*bonus, false, klass.Bonus, why))
                    return fail("'bonus' " + why);
            }
        } else {
            if (!AllowKeys(entry,
                           {"id", "name", "description", "stats", "growth", "skills", "passives",
                            "picks", "starter", "rarity", "systemSkills"},
                           unknown))
                return fail("unknown field " + Quote(unknown));
            std::string why;
            const auto stats = entry.find("stats");
            if (!ReadStatBlock(*stats, true, klass.Stats, why))
                return fail("'stats' " + why);
            for (const std::string_view id : kStatIds) {
                if (klass.Stats.Get(id) < 0)
                    return fail(std::string(id) + " must be zero or more on a base class");
            }
        }

        const auto starterFlag = entry.find("starter");
        if (starterFlag != entry.end()) {
            if (!starterFlag->is_boolean())
                return fail("'starter' must be true or false");
            if (starterFlag->get<bool>() && evolution)
                return fail("an evolution cannot be a starter");
            klass.Starter = starterFlag->get<bool>();
        }

        const auto growth = entry.find("growth");
        if (growth == entry.end())
            return fail("'growth' is required");
        std::string why;
        if (!ReadStatBlock(*growth, !evolution, klass.Growth, why))
            return fail("'growth' " + why);
        for (const std::string_view id : kStatIds) {
            if (klass.Growth.Get(id) < 0)
                return fail("growth " + std::string(id) + " must be zero or more");
        }

        if (!ReadGrantList(parsed, entry, "skills", SkillKind::Active, true, true, klass.Skills,
                           why))
            return fail(why);
        if (!ReadGrantList(parsed, entry, "passives", SkillKind::Passive, true, true,
                           klass.Passives, why))
            return fail(why);
        if (evolution && klass.Skills.empty())
            return fail("an evolution must add at least one skill");
        if (evolution && klass.Passives.empty())
            return fail("an evolution must add at least one passive");
        if (!ReadPicks(parsed, entry, klass, why))
            return fail(why);

        if (!OptionalId(entry, "rarity", klass.Rarity, error))
            return fail(error);
        if (!klass.Rarity.empty() && !IsId(klass.Rarity))
            return fail("'rarity' must be an id");
        if (entry.contains("offer") || entry.contains("meld")) {
            if (!evolution)
                return fail("a base class has no offer");
            std::string offer;
            if (!RequireString(entry, "offer", offer, error))
                return fail(error);
            if (offer == "guaranteed")
                klass.Offer = EvolutionOffer::Guaranteed;
            else if (offer == "meld")
                klass.Offer = EvolutionOffer::Meld;
            else
                return fail("'offer' must be guaranteed or meld");
            if (klass.Offer == EvolutionOffer::Meld) {
                const auto meld = entry.find("meld");
                if (meld == entry.end())
                    return fail("a meld needs meld");
                if (!ReadDeed(*meld, klass.Meld, why))
                    return fail(why);
            } else if (entry.contains("meld")) {
                return fail("meld is only set when offer is meld");
            }
        }
        if (evolution) {
            if (!OptionalString(entry, "observed", klass.Observed, error) ||
                !OptionalString(entry, "observedFallback", klass.ObservedFallback, error))
                return fail(error);
            if (entry.contains("observe")) {
                if (!ReadDeed(entry["observe"], klass.Observe, why))
                    return fail(why);
                klass.HasObserve = true;
            }
            if (klass.Offer == EvolutionOffer::Meld && entry.contains("observedFallback"))
                return fail("a meld has no observedFallback");
            if (klass.Offer == EvolutionOffer::Guaranteed && entry.contains("observe") &&
                klass.Observed.empty())
                return fail("an observe deed needs observed");
        } else if (entry.contains("observed") || entry.contains("observedFallback") ||
                   entry.contains("observe")) {
            return fail("a base class has no observation");
        }
        const auto systemSkills = entry.find("systemSkills");
        if (systemSkills != entry.end()) {
            if (!systemSkills->is_array())
                return fail("'systemSkills' must be a list");
            for (const Json& ruleEntry : *systemSkills) {
                if (!ruleEntry.is_object())
                    return fail("system skill entries must be objects");
                std::string ruleUnknown;
                if (!AllowKeys(ruleEntry, {"id", "skill", "deed"}, ruleUnknown))
                    return fail("unknown field " + Quote(ruleUnknown));
                SystemSkillRule rule;
                if (!RequireString(ruleEntry, "id", rule.Id, error) ||
                    !RequireString(ruleEntry, "skill", rule.Skill, error))
                    return fail(error);
                if (!IsId(rule.Id) || !IsId(rule.Skill))
                    return fail("a system skill id must be an id");
                for (const SystemSkillRule& prior : klass.SystemSkills) {
                    if (prior.Id == rule.Id)
                        return fail("system skill " + Quote(rule.Id) + " is listed twice");
                }
                const SkillDef* skill = FindId(parsed.Skills, rule.Skill);
                if (skill == nullptr)
                    return fail("skill " + Quote(rule.Skill) + " does not exist");
                if (skill->Kind != SkillKind::Active)
                    return fail("skill " + Quote(rule.Skill) + " is not active");
                const auto ruleDeed = ruleEntry.find("deed");
                if (ruleDeed == ruleEntry.end())
                    return fail("system skill " + Quote(rule.Id) + " needs a deed");
                if (!ReadDeed(*ruleDeed, rule.Deed, why))
                    return fail(why);
                klass.SystemSkills.push_back(std::move(rule));
            }
        }

        if (!RequireString(entry, "name", klass.Name, error) ||
            !RequireString(entry, "description", klass.Description, error))
            return fail(error);
        parsed.Classes.push_back(std::move(klass));
    }
    return true;
}

bool OptionalRange(const Json& object, const char* key, i32 min, i32 max, std::optional<i32>& out,
                   std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    i32 value = 0;
    if (!ReadInt(*it, min, max, value, error)) {
        error = std::string("'") + key + "' " + error;
        return false;
    }
    out = value;
    return true;
}

bool OptionalPhase(const Json& object, std::optional<i32>& out, std::string& error)
{
    const auto it = object.find("phase");
    if (it == object.end())
        return true;
    i32 value = 0;
    if (!ReadInt(*it, 1, 2, value, error)) {
        error = "'phase' " + error;
        return false;
    }
    out = value;
    return true;
}

bool OptionalStatusId(const Parsed& parsed, const Json& object, const char* key, std::string& out,
                      std::string& error)
{
    if (!OptionalId(object, key, out, error))
        return false;
    if (out.empty() || FindId(parsed.Statuses, out) != nullptr)
        return true;
    error = std::string("'") + key + "' status " + Quote(out) + " does not exist";
    return false;
}

bool GrantHas(const std::vector<SkillGrant>& skills, std::string_view id)
{
    for (const SkillGrant& grant : skills) {
        if (grant.Id == id)
            return true;
    }
    return false;
}

bool PatternHas(const std::vector<std::string>& pattern, std::string_view id)
{
    for (const std::string& step : pattern) {
        if (step == id)
            return true;
    }
    return false;
}

// `ai` is optional. Each rule is an ordered interrupt. The loader checks the skill and
// status ids here; the fight only reads the list.
bool ReadAi(const Parsed& parsed, const Json& entry, EnemyDef& enemy, std::string& error)
{
    const auto ai = entry.find("ai");
    if (ai == entry.end())
        return true;
    if (!ai->is_array()) {
        error = "'ai' must be a list";
        return false;
    }
    i32 index = 0;
    for (const Json& ruleJson : *ai) {
        ++index;
        const std::string where = "'ai' rule " + std::to_string(index);
        if (!ruleJson.is_object()) {
            error = where + " must be an object";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(ruleJson, {"if", "do", "skill"}, unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        const auto condition = ruleJson.find("if");
        if (condition == ruleJson.end() || !condition->is_object()) {
            error = where + ": 'if' must be an object";
            return false;
        }
        if (!AllowKeys(*condition,
                       {"selfHpAtMost", "selfHpAtLeast", "targetHpAtMost", "targetHpAtLeast",
                        "allyHpAtMost", "allyCountAtMost", "allyCountAtLeast", "selfStatus",
                        "selfStatusAbsent", "targetStatus", "targetStatusAbsent",
                        "targetGuardAtLeast", "selfHardenAtLeast", "phase", "next"},
                       unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        AiRule rule;
        if (!OptionalRange(*condition, "selfHpAtMost", 0, 100, rule.If.SelfHpAtMost, error) ||
            !OptionalRange(*condition, "selfHpAtLeast", 0, 100, rule.If.SelfHpAtLeast, error) ||
            !OptionalRange(*condition, "targetHpAtMost", 0, 100, rule.If.TargetHpAtMost, error) ||
            !OptionalRange(*condition, "targetHpAtLeast", 0, 100, rule.If.TargetHpAtLeast, error) ||
            !OptionalRange(*condition, "allyHpAtMost", 0, 100, rule.If.AllyHpAtMost, error) ||
            !OptionalRange(*condition, "allyCountAtMost", 0, 9, rule.If.AllyCountAtMost, error) ||
            !OptionalRange(*condition, "allyCountAtLeast", 0, 9, rule.If.AllyCountAtLeast,
                           error) ||
            !OptionalRange(*condition, "targetGuardAtLeast", 0, 100, rule.If.TargetGuardAtLeast,
                           error) ||
            !OptionalRange(*condition, "selfHardenAtLeast", 0, 9999, rule.If.SelfHardenAtLeast,
                           error) ||
            !OptionalPhase(*condition, rule.If.Phase, error) ||
            !OptionalStatusId(parsed, *condition, "selfStatus", rule.If.SelfStatus, error) ||
            !OptionalStatusId(parsed, *condition, "selfStatusAbsent", rule.If.SelfStatusAbsent,
                              error) ||
            !OptionalStatusId(parsed, *condition, "targetStatus", rule.If.TargetStatus, error) ||
            !OptionalStatusId(parsed, *condition, "targetStatusAbsent", rule.If.TargetStatusAbsent,
                              error) ||
            !OptionalId(*condition, "next", rule.If.Next, error)) {
            error = where + ": " + error;
            return false;
        }
        if (!rule.If.Next.empty() && !PatternHas(enemy.Pattern, rule.If.Next)) {
            error = where + ": 'next' skill " + Quote(rule.If.Next) + " is not in the pattern";
            return false;
        }
        std::string action;
        if (!RequireString(ruleJson, "do", action, error)) {
            error = where + ": " + error;
            return false;
        }
        if (action == "pattern")
            rule.Action = AiAction::Pattern;
        else if (action == "skill")
            rule.Action = AiAction::Skill;
        else {
            error = where + ": 'do' must be \"skill\" or \"pattern\"";
            return false;
        }
        if (rule.Action == AiAction::Skill) {
            if (!RequireString(ruleJson, "skill", rule.Skill, error)) {
                error = where + ": " + error;
                return false;
            }
            if (!IsId(rule.Skill)) {
                error = where + ": 'skill' must be an id";
                return false;
            }
            if (!GrantHas(enemy.Skills, rule.Skill)) {
                error = where + ": skill " + Quote(rule.Skill) + " is not in skills";
                return false;
            }
        } else if (ruleJson.contains("skill")) {
            error = where + ": 'skill' is only used when 'do' is \"skill\"";
            return false;
        }
        enemy.Ai.push_back(std::move(rule));
    }
    return true;
}

bool ParseColor(std::string_view text, u8& red, u8& green, u8& blue, std::string& error);

// A drops entry is an object: item is required, message is an optional victory log line.
// A missing message stays empty, and the fight log uses "Found <item name>."
bool ReadDrops(const Json& entry, std::vector<DropDef>& out, std::string& error)
{
    const auto it = entry.find("drops");
    if (it == entry.end()) {
        error = "'drops' is required";
        return false;
    }
    if (!it->is_array()) {
        error = "'drops' must be a list";
        return false;
    }
    out.clear();
    for (const Json& dropJson : *it) {
        if (!dropJson.is_object()) {
            error = "'drops' entries must be objects";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(dropJson, {"item", "message"}, unknown)) {
            error = "'drops' unknown field " + Quote(unknown);
            return false;
        }
        DropDef drop;
        if (!RequireString(dropJson, "item", drop.Item, error)) {
            error = "'drops' " + error;
            return false;
        }
        if (!IsId(drop.Item)) {
            error = "'drops' item " + Quote(drop.Item) +
                    " is not an id (letters, digits and _, starting with a letter)";
            return false;
        }
        for (const DropDef& existing : out) {
            if (existing.Item == drop.Item) {
                error = "'drops' " + Quote(drop.Item) + " is listed twice";
                return false;
            }
        }
        const auto message = dropJson.find("message");
        if (message != dropJson.end()) {
            if (!message->is_string()) {
                error = "'drops' 'message' must be a string";
                return false;
            }
            drop.Message = message->get<std::string>();
            if (drop.Message.empty()) {
                error = "'drops' 'message' must not be empty";
                return false;
            }
        }
        out.push_back(std::move(drop));
    }
    if (out.empty()) {
        error = "'drops' must list at least one item";
        return false;
    }
    return true;
}

bool LoadEnemies(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("enemies");
    if (list == root.end() || !list->is_array()) {
        error = "'enemies' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "enemy entries must be objects";
            return false;
        }
        EnemyDef enemy;
        if (!RequireString(entry, "id", enemy.Id, error))
            return false;
        const std::string where = "enemy " + Quote(enemy.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(enemy.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Enemies, enemy.Id) != nullptr)
            return fail("there is another enemy with this id");
        std::string unknown;
        if (!AllowKeys(entry,
                       {"id", "name", "description", "level", "stats", "skills", "experience",
                        "gold", "boss", "unique", "color", "pattern", "phaseAtPercent",
                        "phaseStatus", "summon", "ai", "drops", "tags"},
                       unknown))
            return fail("unknown field " + Quote(unknown));
        if (!RequireInt(entry, "level", kMinLevel, kMaxLevel, enemy.Level, error))
            return fail(error);
        const auto stats = entry.find("stats");
        if (stats == entry.end())
            return fail("'stats' is required");
        std::string why;
        if (!ReadStatBlock(*stats, true, enemy.Stats, why))
            return fail("'stats' " + why);
        for (const std::string_view id : kStatIds) {
            if (enemy.Stats.Get(id) < 0)
                return fail(std::string(id) + " must be zero or more");
        }
        if (!ReadGrantList(parsed, entry, "skills", SkillKind::Active, true, true, enemy.Skills,
                           why))
            return fail(why);
        if (!RequireInt(entry, "experience", 0, 999999, enemy.Experience, error) ||
            !RequireInt(entry, "gold", 0, 999999, enemy.Gold, error))
            return fail(error);
        if (entry.contains("drops")) {
            std::string dropError;
            if (!ReadDrops(entry, enemy.Drops, dropError))
                return fail(dropError);
        }
        const auto boss = entry.find("boss");
        if (boss != entry.end()) {
            if (!boss->is_boolean())
                return fail("'boss' must be true or false");
            enemy.Boss = boss->get<bool>();
        }
        const auto unique = entry.find("unique");
        if (unique != entry.end()) {
            if (!unique->is_boolean())
                return fail("'unique' must be true or false");
            enemy.Unique = unique->get<bool>();
        }
        const auto color = entry.find("color");
        if (color != entry.end()) {
            if (!color->is_string())
                return fail("'color' must be #RRGGBB");
            std::string colorError;
            if (!ParseColor(color->get<std::string>(), enemy.Red, enemy.Green, enemy.Blue,
                            colorError))
                return fail(colorError);
            enemy.HasColor = true;
        }
        if (entry.contains("pattern")) {
            std::string patternError;
            if (!ReadIdList(entry, "pattern", enemy.Pattern, patternError, true))
                return fail(patternError);
        }
        if (!ReadAi(parsed, entry, enemy, error))
            return fail(error);
        if (!OptionalInt(entry, "phaseAtPercent", 1, 99, enemy.PhaseAtPercent, error) ||
            !OptionalId(entry, "phaseStatus", enemy.PhaseStatus, error))
            return fail(error);
        if (!enemy.PhaseStatus.empty() && enemy.PhaseAtPercent <= 0)
            return fail("'phaseStatus' needs 'phaseAtPercent'");
        const auto summon = entry.find("summon");
        if (summon != entry.end()) {
            if (!summon->is_object())
                return fail("'summon' must be an object");
            std::string summonUnknown;
            if (!AllowKeys(*summon, {"enemy", "every", "ifBlocked"}, summonUnknown))
                return fail("'summon' unknown field " + Quote(summonUnknown));
            if (!RequireString(*summon, "enemy", enemy.SummonId, error))
                return fail(error);
            if (!IsId(enemy.SummonId))
                return fail("'summon' enemy must be an id");
            if (enemy.SummonId == enemy.Id)
                return fail("'summon' cannot name this enemy");
            if (!RequireInt(*summon, "every", 1, 99, enemy.SummonEvery, error))
                return fail(error);
            if (enemy.PhaseAtPercent <= 0)
                return fail("'summon' needs 'phaseAtPercent'");
            const auto blocked = summon->find("ifBlocked");
            if (blocked != summon->end()) {
                if (!blocked->is_string())
                    return fail("'ifBlocked' must be \"act\" or \"fizzle\"");
                const std::string mode = blocked->get<std::string>();
                if (mode == "act")
                    enemy.IfBlocked = BlockedSummon::Act;
                else if (mode == "fizzle")
                    enemy.IfBlocked = BlockedSummon::Fizzle;
                else
                    return fail("'ifBlocked' must be \"act\" or \"fizzle\"");
            }
        }
        std::string tagError;
        if (!ReadTags(entry, enemy.Tags, tagError))
            return fail(tagError);
        if (!RequireString(entry, "name", enemy.Name, error) ||
            !RequireString(entry, "description", enemy.Description, error))
            return fail(error);
        parsed.Enemies.push_back(std::move(enemy));
    }
    i32 bosses = 0;
    for (const EnemyDef& enemy : parsed.Enemies) {
        if (enemy.Boss)
            ++bosses;
    }
    if (bosses != 1) {
        error = "the roster needs exactly one boss";
        return false;
    }
    return true;
}

bool LoadEncounters(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("encounters");
    if (list == root.end() || !list->is_array() || list->empty()) {
        error = "'encounters' must be a list with at least one encounter";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "encounter entries must be objects";
            return false;
        }
        EncounterDef encounter;
        if (!RequireString(entry, "id", encounter.Id, error))
            return false;
        const std::string where = "encounter " + Quote(encounter.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(encounter.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Encounters, encounter.Id) != nullptr)
            return fail("there is another encounter with this id");
        std::string unknown;
        if (!AllowKeys(entry, {"id", "name", "enemies", "zone"}, unknown))
            return fail("unknown field " + Quote(unknown));
        const auto zoneField = entry.find("zone");
        if (zoneField != entry.end()) {
            if (!zoneField->is_string())
                return fail("'zone' must be a string");
            encounter.Zone = zoneField->get<std::string>();
            if (encounter.Zone.empty())
                return fail("'zone' must not be empty");
        }
        std::string listed;
        if (!ReadIdList(entry, "enemies", encounter.Enemies, listed, true))
            return fail(listed);
        if (encounter.Enemies.empty())
            return fail("'enemies' must list at least one enemy");
        for (usize index = 0; index < encounter.Enemies.size(); ++index) {
            const std::string& enemyId = encounter.Enemies[index];
            const EnemyDef* foe = FindId(parsed.Enemies, enemyId);
            if (foe == nullptr)
                return fail("enemy " + Quote(enemyId) + " does not exist");
            if (!foe->Unique)
                continue;
            for (usize earlier = 0; earlier < index; ++earlier) {
                if (encounter.Enemies[earlier] == enemyId)
                    return fail("enemy " + Quote(enemyId) + " can appear at most once");
            }
        }
        if (!RequireString(entry, "name", encounter.Name, error))
            return fail(error);
        parsed.Encounters.push_back(std::move(encounter));
    }
    return true;
}

bool ReadRequires(const Parsed& parsed, const Json& entry, ItemDef& item, std::string& error)
{
    const auto requirement = entry.find("requires");
    if (requirement == entry.end())
        return true;
    if (!requirement->is_object()) {
        error = "'requires' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*requirement, {"defeated"}, unknown)) {
        error = "'requires' unknown field " + Quote(unknown);
        return false;
    }
    if (!ReadIdList(*requirement, "defeated", item.RequiresDefeated, error))
        return false;
    if (item.RequiresDefeated.empty()) {
        error = "'requires.defeated' must list at least one foe";
        return false;
    }
    for (const std::string& foe : item.RequiresDefeated) {
        if (FindId(parsed.Enemies, foe) == nullptr) {
            error = "foe " + Quote(foe) + " does not exist";
            return false;
        }
    }
    return true;
}

bool LoadItems(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("items");
    if (list == root.end() || !list->is_array()) {
        error = "'items' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "item entries must be objects";
            return false;
        }
        ItemDef item;
        if (!RequireString(entry, "id", item.Id, error))
            return false;
        const std::string where = "item " + Quote(item.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(item.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Items, item.Id) != nullptr)
            return fail("there is another item with this id");
        std::string unknown;
        if (!AllowKeys(entry,
                       {"id", "name", "description", "icon", "rarity", "slot", "bonus", "value",
                        "twoHanded", "heal", "focus", "grants", "requires", "tags"},
                       unknown))
            return fail("unknown field " + Quote(unknown));
        if (!RequireString(entry, "icon", item.Icon, error) ||
            !RequireString(entry, "rarity", item.Rarity, error))
            return fail(error);
        if (!IsId(item.Icon))
            return fail("icon must be letters, digits and _, starting with a letter");
        if (!IsId(item.Rarity))
            return fail("rarity must be letters, digits and _, starting with a letter");
        std::string slot;
        if (!RequireString(entry, "slot", slot, error))
            return fail(error);
        if (slot == "weapon")
            item.Slot = GearSlot::Weapon;
        else if (slot == "offhand")
            item.Slot = GearSlot::Offhand;
        else if (slot == "armor")
            item.Slot = GearSlot::Armor;
        else if (slot == "accessory")
            item.Slot = GearSlot::Accessory;
        else if (slot == "consumable")
            item.Slot = GearSlot::Consumable;
        else
            return fail("'slot' must be \"weapon\", \"offhand\", \"armor\", \"accessory\" or "
                        "\"consumable\"");
        if (item.Slot == GearSlot::Consumable) {
            if (!Absent(entry, "bonus", "a consumable", error) ||
                !Absent(entry, "twoHanded", "a consumable", error) ||
                !Absent(entry, "grants", "a consumable", error))
                return fail(error);
            if (!OptionalInt(entry, "heal", 0, 9999, item.Heal, error) ||
                !OptionalInt(entry, "focus", 0, 99, item.Focus, error))
                return fail(error);
            if (item.Heal <= 0 && item.Focus <= 0)
                return fail("a consumable needs 'heal' or 'focus'");
        } else {
            if (!Absent(entry, "heal", ToString(item.Slot), error) ||
                !Absent(entry, "focus", ToString(item.Slot), error))
                return fail(error);
            if (item.Slot == GearSlot::Weapon) {
                const auto hands = entry.find("twoHanded");
                if (hands != entry.end()) {
                    if (!hands->is_boolean())
                        return fail("'twoHanded' must be true or false");
                    item.TwoHanded = hands->get<bool>();
                }
            } else if (!Absent(entry, "twoHanded", ToString(item.Slot), error)) {
                return fail(error);
            }
            const auto bonus = entry.find("bonus");
            if (bonus == entry.end())
                return fail("'bonus' is required");
            std::string why;
            if (!ReadStatBlock(*bonus, false, item.Bonus, why))
                return fail("'bonus' " + why);
        }
        if (!RequireInt(entry, "value", 0, 999999, item.Value, error))
            return fail(error);
        std::string requiresError;
        if (!ReadRequires(parsed, entry, item, requiresError))
            return fail(requiresError);
        std::string grantError;
        if (!ReadGrantList(parsed, entry, "grants", SkillKind::Active, false, false, item.Grants,
                           grantError))
            return fail(grantError);
        if (item.Slot != GearSlot::Consumable) {
            i32 activeGrants = 0;
            for (const SkillGrant& listed : item.Grants) {
                if (listed.Resolved.Kind == SkillKind::Active)
                    ++activeGrants;
            }
            if (activeGrants > 1)
                return fail("an item grants at most one active skill");
        }
        std::string tagError;
        if (!ReadTags(entry, item.Tags, tagError))
            return fail(tagError);
        if (!RequireString(entry, "name", item.Name, error) ||
            !RequireString(entry, "description", item.Description, error))
            return fail(error);
        parsed.Items.push_back(std::move(item));
    }
    return true;
}

int HexNibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool ParseColor(std::string_view text, u8& red, u8& green, u8& blue, std::string& error)
{
    if (text.size() != 7 || text[0] != '#') {
        error = "'color' must be #RRGGBB";
        return false;
    }
    const int r0 = HexNibble(text[1]);
    const int r1 = HexNibble(text[2]);
    const int g0 = HexNibble(text[3]);
    const int g1 = HexNibble(text[4]);
    const int b0 = HexNibble(text[5]);
    const int b1 = HexNibble(text[6]);
    if (r0 < 0 || r1 < 0 || g0 < 0 || g1 < 0 || b0 < 0 || b1 < 0) {
        error = "'color' must be #RRGGBB";
        return false;
    }
    red = static_cast<u8>(r0 * 16 + r1);
    green = static_cast<u8>(g0 * 16 + g1);
    blue = static_cast<u8>(b0 * 16 + b1);
    return true;
}

bool LoadRarities(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("rarities");
    if (list == root.end() || !list->is_array()) {
        error = "'rarities' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "rarity entries must be objects";
            return false;
        }
        RarityDef rarity;
        if (!RequireString(entry, "id", rarity.Id, error))
            return false;
        const std::string where = "rarity " + Quote(rarity.Id);
        if (!IsId(rarity.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (FindId(parsed.Rarities, rarity.Id) != nullptr) {
            error = where + ": there is another rarity with this id";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry,
                       {"id", "name", "color", "uniquePerType", "freePoints", "titleSlots"},
                       unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        std::string color;
        if (!RequireString(entry, "name", rarity.Name, error) ||
            !RequireString(entry, "color", color, error)) {
            error = where + ": " + error;
            return false;
        }
        std::string why;
        if (!ParseColor(color, rarity.Red, rarity.Green, rarity.Blue, why)) {
            error = where + ": " + why;
            return false;
        }
        const auto unique = entry.find("uniquePerType");
        if (unique != entry.end()) {
            if (!unique->is_boolean()) {
                error = where + ": 'uniquePerType' must be true or false";
                return false;
            }
            rarity.UniquePerType = unique->get<bool>();
        }
        if (!OptionalInt(entry, "freePoints", 0, 99, rarity.FreePoints, why) ||
            !OptionalInt(entry, "titleSlots", 0, 99, rarity.TitleSlots, why)) {
            error = where + ": " + why;
            return false;
        }
        parsed.Rarities.push_back(std::move(rarity));
    }
    return true;
}

bool LoadIconSheet(const Json& root, Parsed& parsed, std::string& error)
{
    if (!root.is_object()) {
        error = "the file must be a JSON object";
        return false;
    }
    for (auto it = root.begin(); it != root.end(); ++it) {
        IconDef icon;
        icon.Id = it.key();
        const std::string where = "icon " + Quote(icon.Id);
        if (!IsId(icon.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (FindId(parsed.Icons, icon.Id) != nullptr) {
            error = where + ": there is another icon with this id";
            return false;
        }
        if (!it->is_object()) {
            error = where + ": must be an object with x, y, w, and h";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(*it, {"x", "y", "w", "h"}, unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        std::string why;
        if (!RequireInt(*it, "x", 0, 4096, icon.X, why) ||
            !RequireInt(*it, "y", 0, 4096, icon.Y, why) ||
            !RequireInt(*it, "w", 1, 4096, icon.Width, why) ||
            !RequireInt(*it, "h", 1, 4096, icon.Height, why)) {
            error = where + ": " + why;
            return false;
        }
        parsed.Icons.push_back(std::move(icon));
    }
    if (parsed.Icons.empty()) {
        error = "needs at least one icon";
        return false;
    }
    return true;
}

bool ParseFlagExpr(std::string_view text, FlagExpr& out, std::string& error)
{
    out = {};
    std::string_view body = text;
    if (!body.empty() && body.front() == '!') {
        out.Negate = true;
        body.remove_prefix(1);
    }
    if (body.empty()) {
        error = "unknown flag syntax " + Quote(text);
        return false;
    }
    usize dot = std::string_view::npos;
    for (usize index = 0; index < body.size(); ++index) {
        const char c = body[index];
        if (c == '.') {
            if (dot != std::string_view::npos || index == 0 || index + 1 >= body.size()) {
                error = "unknown flag syntax " + Quote(text);
                return false;
            }
            dot = index;
            continue;
        }
        const bool idChar = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '_';
        if (!idChar) {
            error = "unknown flag syntax " + Quote(text);
            return false;
        }
    }
    if (dot == std::string_view::npos) {
        out.Head.assign(body);
        if (!IsId(out.Head)) {
            error = "unknown flag syntax " + Quote(text);
            return false;
        }
        return true;
    }
    out.Head.assign(body.substr(0, dot));
    out.Tail.assign(body.substr(dot + 1));
    if (!IsId(out.Head) || !IsId(out.Tail)) {
        error = "unknown flag syntax " + Quote(text);
        return false;
    }
    return true;
}

// Missing key leaves `out` empty. A dotted expression or a negation is not a flag that
// a node can set. Those are reads, and sets rejects them as unknown syntax.
bool ReadFlagSets(const Json& object, const char* key, std::vector<std::string>& out,
                  std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    out.clear();
    for (const Json& entry : *it) {
        if (!entry.is_string()) {
            error = std::string("'") + key + "' entries must be strings";
            return false;
        }
        const std::string text = entry.get<std::string>();
        FlagExpr expr;
        std::string why;
        if (!ParseFlagExpr(text, expr, why) || expr.Negate || !expr.Tail.empty()) {
            error = "unknown flag syntax " + Quote(text);
            return false;
        }
        out.push_back(std::move(expr.Head));
    }
    return true;
}

bool ReadFlagExprs(const Json& object, const char* key, std::vector<FlagExpr>& out,
                   std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    out.clear();
    for (const Json& entry : *it) {
        if (!entry.is_string()) {
            error = std::string("'") + key + "' entries must be strings";
            return false;
        }
        FlagExpr expr;
        if (!ParseFlagExpr(entry.get<std::string>(), expr, error))
            return false;
        out.push_back(std::move(expr));
    }
    return true;
}

bool PlainTalkText(std::string_view text, std::string& error)
{
    if (text.find('{') != std::string_view::npos || text.find('}') != std::string_view::npos) {
        error = "must not use a placeholder";
        return false;
    }
    return true;
}

// A titleSense line may name the fact's name and description. Any other brace is a
// typo, the same way a skill description rejects a field it does not have.
bool TitleSensePlaceholders(std::string_view text, std::string& error)
{
    std::string_view rest = text;
    while (!rest.empty()) {
        const usize open = rest.find('{');
        if (open == std::string_view::npos)
            return true;
        const usize close = rest.find('}', open);
        if (close == std::string_view::npos) {
            error = "a placeholder must close";
            return false;
        }
        const std::string token(rest.substr(open, close - open + 1));
        if (token != "{title.name}" && token != "{title.description}") {
            error = "unknown placeholder " + token;
            return false;
        }
        rest.remove_prefix(close + 1);
    }
    return true;
}

bool ReadTitleSenseLine(const Json& entry, const Parsed& parsed, TitleSenseLine& line,
                        std::string& error)
{
    if (!entry.is_object()) {
        error = "line entries must be objects";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(entry,
                   {"line", "titleEquipped", "titleOwned", "titleHeard", "anyTitleEquipped",
                    "fallback", "when"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireString(entry, "line", line.Line, error))
        return false;
    if (!TitleSensePlaceholders(line.Line, error))
        return false;
    const bool equipped = entry.contains("titleEquipped");
    const bool owned = entry.contains("titleOwned");
    const bool heard = entry.contains("titleHeard");
    const bool anyWorn = entry.contains("anyTitleEquipped");
    const bool fallback = entry.contains("fallback");
    const bool when = entry.contains("when");
    const int conditions = static_cast<int>(equipped) + static_cast<int>(owned) +
                           static_cast<int>(heard) + static_cast<int>(anyWorn) +
                           static_cast<int>(fallback) + static_cast<int>(when);
    if (conditions != 1) {
        error = "needs one of titleEquipped, titleOwned, titleHeard, anyTitleEquipped, when, or "
                "fallback";
        return false;
    }
    if (when) {
        if (!entry["when"].is_object()) {
            error = "'when' must be a deed";
            return false;
        }
        if (!ReadDeed(entry["when"], line.WhenDeed, error))
            return false;
        line.When = TitleSenseWhen::Deed;
        return true;
    }
    if (equipped || owned || heard) {
        const char* key = equipped ? "titleEquipped" : (owned ? "titleOwned" : "titleHeard");
        if (!entry[key].is_string()) {
            error = std::string("'") + key + "' must be a title id";
            return false;
        }
        line.TitleId = entry[key].get<std::string>();
        if (equipped)
            line.When = TitleSenseWhen::Equipped;
        else if (owned)
            line.When = TitleSenseWhen::Owned;
        else
            line.When = TitleSenseWhen::Heard;
        if (!IsId(line.TitleId)) {
            error = std::string("'") + key + "' must be a title id";
            return false;
        }
        if (FindId(parsed.Titles, line.TitleId) == nullptr) {
            error = "title " + Quote(line.TitleId) + " does not exist";
            return false;
        }
        // A rumor hints. It does not print the title's name or description.
        if (heard && line.Line.find('{') != std::string::npos) {
            error = "a titleHeard line cannot name the title";
            return false;
        }
        return true;
    }
    if (anyWorn) {
        if (!entry["anyTitleEquipped"].is_boolean() || !entry["anyTitleEquipped"].get<bool>()) {
            error = "'anyTitleEquipped' must be true";
            return false;
        }
        line.When = TitleSenseWhen::AnyEquipped;
        return true;
    }
    if (!entry["fallback"].is_boolean() || !entry["fallback"].get<bool>()) {
        error = "'fallback' must be true";
        return false;
    }
    line.When = TitleSenseWhen::Fallback;
    return true;
}

// Missing titleSense means this NPC does not remark. The block names the lines in the
// order they are tried. A fallback is the else, so it has to be last.
bool ReadTitleSense(const Json& body, const Parsed& parsed, TitleSense& sense, std::string& error)
{
    const auto block = body.find("titleSense");
    if (block == body.end())
        return true;
    if (!block->is_object()) {
        error = "'titleSense' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*block, {"lines"}, unknown)) {
        error = "titleSense: unknown field " + Quote(unknown);
        return false;
    }
    const auto lines = block->find("lines");
    if (lines == block->end() || !lines->is_array()) {
        error = "titleSense: 'lines' must be a list";
        return false;
    }
    if (lines->empty()) {
        error = "titleSense: 'lines' must list at least one line";
        return false;
    }
    bool sawFallback = false;
    for (const Json& entry : *lines) {
        if (sawFallback) {
            error = "titleSense: fallback must be the last line";
            return false;
        }
        TitleSenseLine line;
        if (!ReadTitleSenseLine(entry, parsed, line, error)) {
            error = "titleSense: " + error;
            return false;
        }
        if (line.When == TitleSenseWhen::Fallback)
            sawFallback = true;
        sense.Lines.push_back(std::move(line));
    }
    return true;
}

// Missing key leaves the NPC silent about rumors. A present value is seconds, zero or more.
bool ReadHearsAfter(const Json& body, f32& seconds, std::string& error)
{
    seconds = -1.0f;
    const auto it = body.find("hearsAfterSeconds");
    if (it == body.end())
        return true;
    if (!it->is_number()) {
        error = "'hearsAfterSeconds' must be a number";
        return false;
    }
    const double number = it->get<double>();
    if (!std::isfinite(number)) {
        error = "'hearsAfterSeconds' must be a number";
        return false;
    }
    if (number < 0.0 || number > 1000000.0) {
        error = "'hearsAfterSeconds' must be between 0 and 1000000";
        return false;
    }
    seconds = static_cast<f32>(number);
    return true;
}

bool LoadDialogueFile(const Json& root, const std::string& stem, Parsed& parsed, std::string& error)
{
    const auto body = root.find("dialogue");
    if (body == root.end() || !body->is_object()) {
        error = "'dialogue' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"id", "name", "portrait", "seesTitles", "hearsAfterSeconds", "titleSense",
                    "nodes"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    DialogueDef talk;
    if (!RequireString(*body, "id", talk.Id, error))
        return false;
    if (!IsId(talk.Id)) {
        error = "dialogue id must be letters, digits and _, starting with a letter";
        return false;
    }
    if (talk.Id != stem) {
        error = "id " + Quote(talk.Id) + " does not match the file name";
        return false;
    }
    if (FindId(parsed.Dialogues, talk.Id) != nullptr) {
        error = "there is another dialogue with this id";
        return false;
    }
    if (!RequireString(*body, "name", talk.Name, error))
        return false;
    std::string nameWhy;
    if (!PlainTalkText(talk.Name, nameWhy)) {
        error = "name " + nameWhy;
        return false;
    }
    if (!OptionalString(*body, "portrait", talk.Portrait, error))
        return false;
    if (!talk.Portrait.empty() && !IsId(talk.Portrait)) {
        error = "'portrait' must be letters, digits and _, starting with a letter";
        return false;
    }
    if (!OptionalBool(*body, "seesTitles", talk.SeesTitles, error))
        return false;
    if (!ReadHearsAfter(*body, talk.HearsAfterSeconds, error))
        return false;
    if (talk.SeesTitles && talk.HearsAfterSeconds >= 0.0f) {
        error = "seesTitles and hearsAfterSeconds cannot both be set";
        return false;
    }
    if (!ReadTitleSense(*body, parsed, talk.Sense, error))
        return false;
    if (!talk.SeesTitles) {
        for (const TitleSenseLine& line : talk.Sense.Lines) {
            if (line.When == TitleSenseWhen::Equipped) {
                error = "titleEquipped needs seesTitles";
                return false;
            }
            if (line.When == TitleSenseWhen::AnyEquipped) {
                error = "anyTitleEquipped needs seesTitles";
                return false;
            }
        }
    }
    const auto nodes = body->find("nodes");
    if (nodes == body->end() || !nodes->is_array()) {
        error = "'nodes' must be a list";
        return false;
    }
    if (nodes->empty()) {
        error = "'nodes' must list at least one node";
        return false;
    }
    for (const Json& entry : *nodes) {
        if (!entry.is_object()) {
            error = "node entries must be objects";
            return false;
        }
        DialogueNode node;
        if (!RequireString(entry, "id", node.Id, error))
            return false;
        const std::string where = "node " + Quote(node.Id);
        if (!IsId(node.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (talk.FindNode(node.Id) != nullptr) {
            error = where + ": there is another node with this id";
            return false;
        }
        if (!AllowKeys(entry, {"id", "line", "note", "requires", "sets", "choices"}, unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        if (!RequireString(entry, "line", node.Line, error)) {
            error = where + ": " + error;
            return false;
        }
        std::string why;
        if (!PlainTalkText(node.Line, why)) {
            error = where + ": line " + why;
            return false;
        }
        const auto note = entry.find("note");
        if (note != entry.end()) {
            if (!note->is_string()) {
                error = where + ": 'note' must be a string";
                return false;
            }
            node.Note = note->get<std::string>();
            if (node.Note.empty()) {
                error = where + ": 'note' must not be empty";
                return false;
            }
        }
        if (!ReadFlagExprs(entry, "requires", node.Requires, why) ||
            !ReadFlagSets(entry, "sets", node.Sets, why)) {
            error = where + ": " + why;
            return false;
        }
        const auto choices = entry.find("choices");
        if (choices == entry.end() || !choices->is_array()) {
            error = where + ": 'choices' must be a list";
            return false;
        }
        for (const Json& choiceEntry : *choices) {
            if (!choiceEntry.is_object()) {
                error = where + ": choice entries must be objects";
                return false;
            }
            if (!AllowKeys(choiceEntry, {"text", "next", "end", "action", "requires", "sets"},
                           unknown)) {
                error = where + ": unknown field " + Quote(unknown);
                return false;
            }
            DialogueChoice choice;
            if (!RequireString(choiceEntry, "text", choice.Text, error)) {
                error = where + ": " + error;
                return false;
            }
            if (!PlainTalkText(choice.Text, why)) {
                error = where + ": choice text " + why;
                return false;
            }
            const bool hasNext = choiceEntry.contains("next");
            const bool hasEnd = choiceEntry.contains("end");
            const bool hasAction = choiceEntry.contains("action");
            const int destinations = static_cast<int>(hasNext) + static_cast<int>(hasEnd) +
                                     static_cast<int>(hasAction);
            if (destinations != 1) {
                error = where + ": choice " + Quote(choice.Text) +
                        " needs one of next, end, or action";
                return false;
            }
            if (hasNext) {
                if (!choiceEntry["next"].is_string()) {
                    error = where + ": 'next' must be a node id";
                    return false;
                }
                choice.Kind = TalkChoiceKind::Next;
                choice.Next = choiceEntry["next"].get<std::string>();
                if (!IsId(choice.Next)) {
                    error = where + ": 'next' must be a node id";
                    return false;
                }
            } else if (hasEnd) {
                if (!choiceEntry["end"].is_boolean() || !choiceEntry["end"].get<bool>()) {
                    error = where + ": 'end' must be true";
                    return false;
                }
                choice.Kind = TalkChoiceKind::End;
            } else {
                if (!choiceEntry["action"].is_string()) {
                    error = where + ": 'action' must be an id";
                    return false;
                }
                choice.Action = choiceEntry["action"].get<std::string>();
                if (!IsId(choice.Action) || !KnownTalkAction(choice.Action)) {
                    error = where + ": unknown action " + Quote(choice.Action);
                    return false;
                }
                choice.Kind = TalkChoiceKind::Action;
            }
            if (!ReadFlagExprs(choiceEntry, "requires", choice.Requires, why) ||
                !ReadFlagSets(choiceEntry, "sets", choice.Sets, why)) {
                error = where + ": " + why;
                return false;
            }
            node.Choices.push_back(std::move(choice));
        }
        talk.Nodes.push_back(std::move(node));
    }
    for (const DialogueNode& node : talk.Nodes) {
        const std::string where = "node " + Quote(node.Id);
        for (const DialogueChoice& choice : node.Choices) {
            if (choice.Kind != TalkChoiceKind::Next)
                continue;
            if (talk.FindNode(choice.Next) == nullptr) {
                error = where + ": next " + Quote(choice.Next) + " does not exist";
                return false;
            }
        }
    }
    parsed.Dialogues.push_back(std::move(talk));
    return true;
}

bool LoadShop(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("shop");
    if (body == root.end() || !body->is_object()) {
        error = "'shop' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"id", "name", "keeper", "dialogue", "bagSlots", "stackSize", "sellNumerator",
                    "sellDenominator", "stock"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    ShopDef shop;
    if (!RequireString(*body, "id", shop.Id, error))
        return false;
    if (!IsId(shop.Id)) {
        error = "shop id must be letters, digits and _, starting with a letter";
        return false;
    }
    if (!RequireString(*body, "name", shop.Name, error) ||
        !RequireString(*body, "keeper", shop.Keeper, error) ||
        !OptionalId(*body, "dialogue", shop.Dialogue, error))
        return false;
    if (!RequireInt(*body, "bagSlots", 1, 24, shop.BagSlots, error) ||
        !RequireInt(*body, "stackSize", 1, 99, shop.StackSize, error) ||
        !RequireInt(*body, "sellNumerator", 0, 999, shop.SellNumerator, error) ||
        !RequireInt(*body, "sellDenominator", 1, 999, shop.SellDenominator, error))
        return false;
    if (!ReadIdList(*body, "stock", shop.Stock, error))
        return false;
    if (shop.Stock.empty()) {
        error = "'stock' must list at least one item";
        return false;
    }
    parsed.Shop = std::move(shop);
    return true;
}

bool LoadCombat(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("combat");
    if (body == root.end() || !body->is_object()) {
        error = "'combat' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"hpPerStamina", "minDamage", "attackNumerator", "attackDenominator",
                    "defenseNumerator", "defenseDenominator", "poolK", "poolM", "focusPerTurn",
                    "focusOnWait", "manaPerTurn", "manaOnWait", "maxFoes"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    CombatRules rules;
    if (!RequireInt(*body, "hpPerStamina", 1, 999, rules.HpPerStamina, error) ||
        !RequireInt(*body, "minDamage", 0, 999, rules.MinDamage, error) ||
        !RequireInt(*body, "attackNumerator", 0, 999, rules.AttackNumerator, error) ||
        !RequireInt(*body, "attackDenominator", 1, 999, rules.AttackDenominator, error) ||
        !RequireInt(*body, "defenseNumerator", 0, 999, rules.DefenseNumerator, error) ||
        !RequireInt(*body, "defenseDenominator", 1, 999, rules.DefenseDenominator, error) ||
        !RequireThousandths(*body, "poolK", 0, 10000, rules.PoolK, error) ||
        !RequireThousandths(*body, "poolM", 0, 10000, rules.PoolM, error) ||
        !RequireInt(*body, "focusPerTurn", 0, 99, rules.FocusPerTurn, error) ||
        !RequireInt(*body, "focusOnWait", 0, 99, rules.FocusOnWait, error) ||
        !RequireInt(*body, "manaPerTurn", 0, 99, rules.ManaPerTurn, error) ||
        !RequireInt(*body, "manaOnWait", 0, 99, rules.ManaOnWait, error) ||
        !RequireInt(*body, "maxFoes", 1, 9, rules.MaxFoes, error))
        return false;
    parsed.Rules = rules;
    return true;
}

// Missing key keeps the color already in `red`. A present key has to be #RRGGBB.
bool ReadColorField(const Json& body, const char* key, u8& red, u8& green, u8& blue,
                    std::string& error)
{
    if (!body.contains(key))
        return true;
    const Json& value = body[key];
    if (!value.is_string()) {
        error = std::string(key) + " must be #RRGGBB";
        return false;
    }
    std::string why;
    if (!ParseColor(value.get<std::string>(), red, green, blue, why)) {
        error = std::string(key) + " " + why;
        return false;
    }
    return true;
}

bool LoadWalk(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("walk");
    if (body == root.end() || !body->is_object()) {
        error = "'walk' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"moveMilliseconds", "settleMilliseconds", "easing", "tilePixels",
                    "heroInsetPercent", "heroColor", "linkColor", "spawnColor", "restColor",
                    "talkColor", "shopColor"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    WalkRules rules;
    if (!RequireInt(*body, "moveMilliseconds", 1, 2000, rules.MoveMilliseconds, error) ||
        !RequireInt(*body, "settleMilliseconds", 1, 2000, rules.SettleMilliseconds, error) ||
        !RequireInt(*body, "tilePixels", 8, 256, rules.TilePixels, error) ||
        !RequireInt(*body, "heroInsetPercent", 0, 45, rules.HeroInsetPercent, error))
        return false;
    std::string easing;
    if (!RequireString(*body, "easing", easing, error))
        return false;
    if (easing == "linear")
        rules.Easing = WalkEase::Linear;
    else if (easing == "smooth")
        rules.Easing = WalkEase::Smooth;
    else {
        error = "easing must be linear or smooth";
        return false;
    }
    std::string heroColor;
    std::string linkColor;
    std::string spawnColor;
    if (!RequireString(*body, "heroColor", heroColor, error) ||
        !RequireString(*body, "linkColor", linkColor, error) ||
        !RequireString(*body, "spawnColor", spawnColor, error))
        return false;
    std::string why;
    if (!ParseColor(heroColor, rules.HeroRed, rules.HeroGreen, rules.HeroBlue, why)) {
        error = "heroColor " + why;
        return false;
    }
    if (!ParseColor(linkColor, rules.LinkRed, rules.LinkGreen, rules.LinkBlue, why)) {
        error = "linkColor " + why;
        return false;
    }
    if (!ParseColor(spawnColor, rules.SpawnRed, rules.SpawnGreen, rules.SpawnBlue, why)) {
        error = "spawnColor " + why;
        return false;
    }
    if (!ReadColorField(*body, "restColor", rules.RestRed, rules.RestGreen, rules.RestBlue, error) ||
        !ReadColorField(*body, "talkColor", rules.TalkRed, rules.TalkGreen, rules.TalkBlue, error) ||
        !ReadColorField(*body, "shopColor", rules.ShopRed, rules.ShopGreen, rules.ShopBlue, error))
        return false;
    parsed.Walk = rules;
    return true;
}

bool ReadNameList(const Json& object, const char* key, std::vector<std::string>& out,
                  std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end() || !it->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    for (const Json& entry : *it) {
        if (!entry.is_string()) {
            error = std::string("'") + key + "' must be names";
            return false;
        }
        const std::string name = entry.get<std::string>();
        if (name.empty()) {
            error = std::string("'") + key + "' must not contain an empty name";
            return false;
        }
        out.push_back(name);
    }
    return true;
}

bool LoadControls(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("controls");
    if (body == root.end() || !body->is_object()) {
        error = "'controls' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"navInitialMilliseconds", "navRepeatMilliseconds", "debugConfirmMilliseconds",
                    "saveSlotCount", "debugRespawned", "debugRespawnBusy", "debugNewGameArmed",
                    "debugNewGame", "pauseTitle", "pauseContinue", "pauseQuit", "titleWordmark",
                    "titleTagline", "titleContinue", "titleNewGame", "titleQuit", "titleOverwrite",
                    "titleOverwriteYes", "titleBack", "titleSlot", "titleSlotEmpty",
                    "titleSlotDamaged", "titleLegacySlot", "titleChooseSlot", "createName",
                    "createClass", "createBegin", "createNameEmpty", "createNameLong",
                    "createNameBad", "actions"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    ControlRules rules;
    if (!RequireInt(*body, "navInitialMilliseconds", 1, 2000, rules.NavInitialMilliseconds,
                    error) ||
        !RequireInt(*body, "navRepeatMilliseconds", 1, 2000, rules.NavRepeatMilliseconds, error) ||
        !RequireInt(*body, "debugConfirmMilliseconds", 1, 10000, rules.DebugConfirmMilliseconds,
                    error) ||
        !RequireInt(*body, "saveSlotCount", kMinSaveSlots, kMaxSaveSlots, rules.SaveSlotCount,
                    error) ||
        !RequireString(*body, "debugRespawned", rules.DebugRespawned, error) ||
        !RequireString(*body, "debugRespawnBusy", rules.DebugRespawnBusy, error) ||
        !RequireString(*body, "debugNewGameArmed", rules.DebugNewGameArmed, error) ||
        !RequireString(*body, "debugNewGame", rules.DebugNewGame, error) ||
        !RequireString(*body, "pauseTitle", rules.PauseTitle, error) ||
        !RequireString(*body, "pauseContinue", rules.PauseContinue, error) ||
        !RequireString(*body, "pauseQuit", rules.PauseQuit, error) ||
        !RequireString(*body, "titleWordmark", rules.TitleWordmark, error) ||
        !RequireString(*body, "titleTagline", rules.TitleTagline, error) ||
        !RequireString(*body, "titleContinue", rules.TitleContinue, error) ||
        !RequireString(*body, "titleNewGame", rules.TitleNewGame, error) ||
        !RequireString(*body, "titleQuit", rules.TitleQuit, error) ||
        !RequireString(*body, "titleOverwrite", rules.TitleOverwrite, error) ||
        !RequireString(*body, "titleOverwriteYes", rules.TitleOverwriteYes, error) ||
        !RequireString(*body, "titleBack", rules.TitleBack, error) ||
        !RequireString(*body, "titleSlot", rules.TitleSlot, error) ||
        !RequireString(*body, "titleSlotEmpty", rules.TitleSlotEmpty, error) ||
        !RequireString(*body, "titleSlotDamaged", rules.TitleSlotDamaged, error) ||
        !RequireString(*body, "titleLegacySlot", rules.TitleLegacySlot, error) ||
        !RequireString(*body, "titleChooseSlot", rules.TitleChooseSlot, error) ||
        !RequireString(*body, "createName", rules.CreateName, error) ||
        !RequireString(*body, "createClass", rules.CreateClass, error) ||
        !RequireString(*body, "createBegin", rules.CreateBegin, error) ||
        !RequireString(*body, "createNameEmpty", rules.CreateNameEmpty, error) ||
        !RequireString(*body, "createNameLong", rules.CreateNameLong, error) ||
        !RequireString(*body, "createNameBad", rules.CreateNameBad, error))
        return false;
    const auto list = body->find("actions");
    if (list == body->end() || !list->is_array()) {
        error = "'actions' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "action entries must be objects";
            return false;
        }
        std::string extra;
        if (!AllowKeys(entry, {"name", "keys", "buttons"}, extra)) {
            error = "unknown field " + Quote(extra);
            return false;
        }
        ControlBind bind;
        if (!RequireString(entry, "name", bind.Name, error))
            return false;
        if (!IsControlAction(bind.Name)) {
            error = "unknown action " + Quote(bind.Name);
            return false;
        }
        if (FindControl(rules, bind.Name) != nullptr) {
            error = "action " + Quote(bind.Name) + " is listed twice";
            return false;
        }
        if (!ReadNameList(entry, "keys", bind.Keys, error) ||
            !ReadNameList(entry, "buttons", bind.Buttons, error))
            return false;
        // Quit is the pause menu's exit. It stays in the action list so the save
        // path has a name, and it has no key: Escape is Pause.
        if (bind.Keys.empty() && bind.Buttons.empty() && bind.Name != kQuit) {
            error = "action " + Quote(bind.Name) + " has no keys or buttons";
            return false;
        }
        rules.Actions.push_back(std::move(bind));
    }
    for (const std::string_view action : kControlActions) {
        if (FindControl(rules, action) == nullptr) {
            error = "missing action " + Quote(action);
            return false;
        }
    }
    parsed.Controls = std::move(rules);
    return true;
}

bool ReadAtlasTiles(const std::filesystem::path& path, PromptSheet& sheet, std::string& error)
{
    std::string text;
    std::string why;
    if (!ReadText(path, text, why)) {
        error = path.filename().string() + ": " + why;
        return false;
    }
    Json root;
    if (!ParseRoot(text, root, why)) {
        error = path.filename().string() + ": " + why;
        return false;
    }
    std::string unknown;
    if (!AllowKeys(root, {"tile_size", "tiles"}, unknown)) {
        error = path.filename().string() + ": unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireInt(root, "tile_size", 1, 256, sheet.TilePixels, error)) {
        error = path.filename().string() + ": " + error;
        return false;
    }
    const auto tiles = root.find("tiles");
    if (tiles == root.end() || !tiles->is_object()) {
        error = path.filename().string() + ": 'tiles' must be an object";
        return false;
    }
    for (auto it = tiles->begin(); it != tiles->end(); ++it) {
        if (!it->is_object()) {
            error = path.filename().string() + ": tile " + Quote(it.key()) + " must be an object";
            return false;
        }
        std::string extra;
        if (!AllowKeys(*it, {"x", "y", "w", "h"}, extra)) {
            error = path.filename().string() + ": unknown field " + Quote(extra);
            return false;
        }
        PromptTile tile;
        tile.Name = it.key();
        if (tile.Name.empty()) {
            error = path.filename().string() + ": a tile needs a name";
            return false;
        }
        if (FindPromptTile(sheet, tile.Name) != nullptr) {
            error = path.filename().string() + ": tile " + Quote(tile.Name) + " is listed twice";
            return false;
        }
        if (!RequireInt(*it, "x", 0, 4096, tile.X, error) ||
            !RequireInt(*it, "y", 0, 4096, tile.Y, error) ||
            !RequireInt(*it, "w", 1, 256, tile.Width, error) ||
            !RequireInt(*it, "h", 1, 256, tile.Height, error)) {
            error = path.filename().string() + ": tile " + Quote(tile.Name) + ": " + error;
            return false;
        }
        if (tile.Width != sheet.TilePixels || tile.Height != sheet.TilePixels) {
            error = path.filename().string() + ": tile " + Quote(tile.Name) +
                    " is not tile_size";
            return false;
        }
        sheet.Tiles.push_back(std::move(tile));
    }
    if (sheet.Tiles.empty()) {
        error = path.filename().string() + ": 'tiles' is empty";
        return false;
    }
    return true;
}

bool LoadPrompts(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("prompts");
    if (body == root.end() || !body->is_object()) {
        error = "'prompts' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"iconScale", "textScale", "gap", "groupGap", "textFamily", "defaultFamily",
                    "devices", "sheets", "glyphs"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    PromptRules rules;
    if (!RequireInt(*body, "iconScale", 1, 32, rules.IconScale, error) ||
        !RequireInt(*body, "textScale", 1, 32, rules.TextScale, error) ||
        !RequireInt(*body, "gap", 0, 64, rules.Gap, error) ||
        !RequireInt(*body, "groupGap", 0, 128, rules.GroupGap, error) ||
        !RequireString(*body, "textFamily", rules.TextFamily, error) ||
        !RequireString(*body, "defaultFamily", rules.DefaultFamily, error))
        return false;
    if (rules.TextFamily.empty() || rules.DefaultFamily.empty()) {
        error = "textFamily and defaultFamily must be named";
        return false;
    }

    const auto devices = body->find("devices");
    if (devices == body->end() || !devices->is_array()) {
        error = "'devices' must be a list";
        return false;
    }
    for (const Json& entry : *devices) {
        if (!entry.is_object()) {
            error = "device entries must be objects";
            return false;
        }
        std::string extra;
        if (!AllowKeys(entry, {"family", "types"}, extra)) {
            error = "unknown field " + Quote(extra);
            return false;
        }
        PromptDevice device;
        if (!RequireString(entry, "family", device.Family, error))
            return false;
        if (device.Family == rules.TextFamily) {
            error = "device family " + Quote(device.Family) + " is the text family";
            return false;
        }
        if (!ReadNameList(entry, "types", device.Types, error))
            return false;
        if (device.Types.empty()) {
            error = "device family " + Quote(device.Family) + " has no types";
            return false;
        }
        for (const std::string& type : device.Types) {
            for (const PromptDevice& earlier : rules.Devices) {
                for (const std::string& used : earlier.Types) {
                    if (used == type) {
                        error = "pad type " + Quote(type) + " is listed twice";
                        return false;
                    }
                }
            }
        }
        rules.Devices.push_back(std::move(device));
    }

    const auto sheets = body->find("sheets");
    if (sheets == body->end() || !sheets->is_array()) {
        error = "'sheets' must be a list";
        return false;
    }
    const std::filesystem::path assets = AssetsRoot(parsed.Directory);
    i32 sharedTile = 0;
    for (const Json& entry : *sheets) {
        if (!entry.is_object()) {
            error = "sheet entries must be objects";
            return false;
        }
        std::string extra;
        if (!AllowKeys(entry, {"family", "image", "atlas"}, extra)) {
            error = "unknown field " + Quote(extra);
            return false;
        }
        PromptSheet sheet;
        std::string image;
        std::string atlas;
        if (!RequireString(entry, "family", sheet.Family, error) ||
            !RequireString(entry, "image", image, error) ||
            !RequireString(entry, "atlas", atlas, error))
            return false;
        if (FindPromptSheet(rules, sheet.Family) != nullptr) {
            error = "sheet " + Quote(sheet.Family) + " is listed twice";
            return false;
        }
        bool knownFamily = false;
        for (const PromptDevice& device : rules.Devices) {
            if (device.Family == sheet.Family)
                knownFamily = true;
        }
        if (!knownFamily) {
            error = "sheet " + Quote(sheet.Family) + " has no device";
            return false;
        }
        sheet.Image = assets / image;
        if (!ReadAtlasTiles(assets / atlas, sheet, error))
            return false;
        if (sharedTile == 0)
            sharedTile = sheet.TilePixels;
        else if (sheet.TilePixels != sharedTile) {
            error = "sheet " + Quote(sheet.Family) + " tile_size does not match";
            return false;
        }
        rules.Sheets.push_back(std::move(sheet));
    }
    if (FindPromptSheet(rules, rules.DefaultFamily) == nullptr) {
        error = "defaultFamily " + Quote(rules.DefaultFamily) + " has no sheet";
        return false;
    }
    if (rules.TextFamily == rules.DefaultFamily) {
        error = "textFamily and defaultFamily must differ";
        return false;
    }

    const auto glyphs = body->find("glyphs");
    if (glyphs == body->end() || !glyphs->is_array()) {
        error = "'glyphs' must be a list";
        return false;
    }
    for (const Json& entry : *glyphs) {
        if (!entry.is_object()) {
            error = "glyph entries must be objects";
            return false;
        }
        std::string extra;
        if (!AllowKeys(entry, {"family", "button", "tile"}, extra)) {
            error = "unknown field " + Quote(extra);
            return false;
        }
        PromptGlyph glyph;
        if (!RequireString(entry, "family", glyph.Family, error) ||
            !RequireString(entry, "button", glyph.Button, error) ||
            !RequireString(entry, "tile", glyph.Tile, error))
            return false;
        const PromptSheet* sheet = FindPromptSheet(rules, glyph.Family);
        if (sheet == nullptr) {
            error = "glyph family " + Quote(glyph.Family) + " has no sheet";
            return false;
        }
        if (FindPromptTile(*sheet, glyph.Tile) == nullptr) {
            error = "glyph tile " + Quote(glyph.Tile) + " is not on " + glyph.Family;
            return false;
        }
        if (!Emerald::FindGamepadButton(glyph.Button)) {
            error = "unknown button " + Quote(glyph.Button);
            return false;
        }
        if (FindPromptGlyph(rules, glyph.Family, glyph.Button) != nullptr) {
            error = "button " + Quote(glyph.Button) + " is listed twice for " + glyph.Family;
            return false;
        }
        rules.Glyphs.push_back(std::move(glyph));
    }
    if (rules.Glyphs.empty()) {
        error = "'glyphs' is empty";
        return false;
    }
    parsed.Prompts = std::move(rules);
    return true;
}

bool ParseMoverKind(std::string_view text, MoverKind& out)
{
    if (text == "idle") {
        out = MoverKind::Idle;
        return true;
    }
    return false;
}

bool LoadMovers(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("movers");
    if (list == root.end() || !list->is_array()) {
        error = "'movers' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "mover entries must be objects";
            return false;
        }
        MoverDef mover;
        if (!RequireString(entry, "id", mover.Id, error))
            return false;
        const std::string where = "mover " + Quote(mover.Id);
        if (!IsId(mover.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (FindId(parsed.Movers, mover.Id) != nullptr) {
            error = where + ": there is another mover with this id";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"id", "kind"}, unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        std::string kind;
        if (!RequireString(entry, "kind", kind, error)) {
            error = where + ": " + error;
            return false;
        }
        if (!ParseMoverKind(kind, mover.Kind)) {
            error = where + ": unknown kind " + Quote(kind);
            return false;
        }
        parsed.Movers.push_back(std::move(mover));
    }
    return true;
}

bool LoadProgress(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("progress");
    if (body == root.end() || !body->is_object()) {
        error = "'progress' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"xpToReach", "usesPerRank", "maxSkillRank", "powerPerRank", "levelHp"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    const auto curve = body->find("xpToReach");
    if (curve == body->end() || !curve->is_array() || curve->empty()) {
        error = "'xpToReach' must be a list of the total XP for each level";
        return false;
    }
    if (curve->size() > 99) {
        error = "'xpToReach' has more than 99 levels";
        return false;
    }
    ProgressRules rules;
    i32 previous = -1;
    usize index = 0;
    for (const Json& entry : *curve) {
        i32 xp = 0;
        if (!ReadInt(entry, 0, 999999, xp, error)) {
            error = "level " + std::to_string(index + 1) + " xp " + error;
            return false;
        }
        if (index == 0 && xp != 0) {
            error = "level 1 xp must be 0";
            return false;
        }
        if (index > 0 && xp <= previous) {
            error = "level " + std::to_string(index + 1) + " xp must be greater than level " +
                    std::to_string(index);
            return false;
        }
        rules.XpToReach.push_back(xp);
        previous = xp;
        ++index;
    }
    const auto uses = body->find("usesPerRank");
    if (uses == body->end()) {
        error = "'usesPerRank' is required";
        return false;
    }
    if (uses->is_number_integer()) {
        i32 step = 0;
        if (!ReadInt(*uses, 1, 999, step, error)) {
            error = "'usesPerRank' " + error;
            return false;
        }
        rules.UsesPerRank.push_back(step);
    } else if (uses->is_array()) {
        if (uses->empty() || uses->size() > 98) {
            error = "'usesPerRank' must list from 1 to 98 thresholds";
            return false;
        }
        i32 priorThreshold = 0;
        for (const Json& entry : *uses) {
            i32 threshold = 0;
            if (!ReadInt(entry, 1, 999, threshold, error)) {
                error = "'usesPerRank' " + error;
                return false;
            }
            if (threshold <= priorThreshold) {
                error = "'usesPerRank' must be strictly increasing";
                return false;
            }
            rules.UsesPerRank.push_back(threshold);
            priorThreshold = threshold;
        }
    } else {
        error = "'usesPerRank' must be an integer or a list of integers";
        return false;
    }
    if (!RequireInt(*body, "maxSkillRank", 1, 99, rules.MaxSkillRank, error) ||
        !RequireInt(*body, "powerPerRank", 0, 999, rules.PowerPerRank, error))
        return false;
    std::string levelHp;
    if (!RequireString(*body, "levelHp", levelHp, error))
        return false;
    if (levelHp == "gained")
        rules.LevelHp = LevelHpRule::Gained;
    else if (levelHp == "full")
        rules.LevelHp = LevelHpRule::Full;
    else if (levelHp == "kept")
        rules.LevelHp = LevelHpRule::Kept;
    else {
        error = "'levelHp' must be gained, full, or kept";
        return false;
    }
    parsed.Progress = std::move(rules);
    return true;
}

bool LoadStatuses(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("statuses");
    if (list == root.end() || !list->is_array()) {
        error = "'statuses' must be a list";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "status entries must be objects";
            return false;
        }
        StatusDef status;
        if (!RequireString(entry, "id", status.Id, error))
            return false;
        const std::string where = "status " + Quote(status.Id);
        auto fail = [&](std::string message) {
            error = where + ": " + std::move(message);
            return false;
        };
        if (!IsId(status.Id))
            return fail("id must be letters, digits and _, starting with a letter");
        if (FindId(parsed.Statuses, status.Id) != nullptr)
            return fail("there is another status with this id");
        std::string unknown;
        if (!AllowKeys(entry,
                       {"id", "name", "description", "damagePerTurn", "turns", "maxStacks",
                        "damageTakenPercent", "damageDealtPercent", "skipAction", "resists", "tags"},
                       unknown))
            return fail("unknown field " + Quote(unknown));
        if (!OptionalInt(entry, "damagePerTurn", 0, 999, status.DamagePerTurn, error) ||
            !RequireInt(entry, "turns", 1, 999, status.Turns, error) ||
            !RequireInt(entry, "maxStacks", 1, 9, status.MaxStacks, error) ||
            !OptionalInt(entry, "damageTakenPercent", 0, 500, status.DamageTakenPercent, error) ||
            !OptionalInt(entry, "damageDealtPercent", 0, 500, status.DamageDealtPercent, error))
            return fail(error);
        const auto skip = entry.find("skipAction");
        if (skip != entry.end()) {
            if (!skip->is_boolean())
                return fail("'skipAction' must be true or false");
            status.SkipAction = skip->get<bool>();
        }
        const auto resists = entry.find("resists");
        if (resists != entry.end()) {
            if (!resists->is_array())
                return fail("'resists' must be a list of status ids");
            for (const Json& resisted : *resists) {
                if (!resisted.is_string() || !IsId(resisted.get<std::string>()))
                    return fail("'resists' must be a list of status ids");
                status.Resists.push_back(resisted.get<std::string>());
            }
        }
        if (!ReadTags(entry, status.Tags, error))
            return fail(error);
        if (status.DamagePerTurn <= 0 && status.DamageTakenPercent <= 0 &&
            status.DamageDealtPercent <= 0 && !status.SkipAction && status.Resists.empty())
            return fail("needs damage, a percent, skipAction, or resists");
        if (!RequireString(entry, "name", status.Name, error) ||
            !RequireString(entry, "description", status.Description, error))
            return fail(error);
        parsed.Statuses.push_back(std::move(status));
    }
    // Every status can be resisted, so the ids are checked once the whole file is read.
    for (const StatusDef& loaded : parsed.Statuses) {
        for (const std::string& blockedId : loaded.Resists) {
            if (blockedId == loaded.Id) {
                error = "status " + Quote(loaded.Id) + ": 'resists' cannot list the status itself";
                return false;
            }
            if (FindId(parsed.Statuses, blockedId) == nullptr) {
                error = "status " + Quote(loaded.Id) + ": 'resists' " + Quote(blockedId) +
                        ", which does not exist";
                return false;
            }
        }
    }
    return true;
}

bool StatusesExist(const Parsed& parsed, const std::vector<EffectDef>& effects,
                   const std::string& where, std::string& error)
{
    for (const EffectDef& effect : effects) {
        if (effect.IfTargetHas.has_value() &&
            FindId(parsed.Statuses, *effect.IfTargetHas) == nullptr) {
            error = where + ": effect " + Quote(effect.Id) + ": 'ifTargetHas' status " +
                    Quote(*effect.IfTargetHas) + " does not exist";
            return false;
        }
        if (!effect.Status.has_value())
            continue;
        if (FindId(parsed.Statuses, *effect.Status) == nullptr) {
            error = where + ": status " + Quote(*effect.Status) + " does not exist";
            return false;
        }
    }
    return true;
}

bool GrantsKnown(const Parsed& parsed, const std::vector<SkillGrant>& grants,
                 const std::string& where, std::string& error)
{
    for (const SkillGrant& grant : grants) {
        if (!StatusesExist(parsed, grant.Resolved.Effects, where, error))
            return false;
    }
    return true;
}

// A description may name this entity's own fields in {braces}. There is no arithmetic.
// A brace that is not a known, present field fails the load.

struct TextScope {
    std::span<const StatDef> Stats;
    std::span<const SchoolDef> Schools;
    std::span<const StatusDef> Statuses;
    std::span<const ClassDef> Classes;
    std::span<const EnemyDef> Enemies;
    const SkillDef* Skill = nullptr;
    const StatusDef* Status = nullptr;
    const ClassDef* Class = nullptr;
    const EnemyDef* Enemy = nullptr;
    const ItemDef* Item = nullptr;
    // Added to damage and reflect power. A fight uses the same (rank - 1) * powerPerRank.
    i32 RankBonus = 0;
};

std::optional<std::string> Number(const std::optional<i32>& amount)
{
    if (!amount.has_value())
        return std::nullopt;
    return std::to_string(*amount);
}

std::optional<std::string> StatName(const TextScope& scope, const std::optional<std::string>& id)
{
    if (!id.has_value())
        return std::nullopt;
    const StatDef* stat = FindId(scope.Stats, *id);
    if (stat == nullptr)
        return std::nullopt;
    return stat->Name;
}

// Status fields, shared by a status's own text and by "{effect.status.field}" on a skill.
// A zero percent or per-turn damage is not that field: the placeholder is then an error.
std::optional<std::string> StatusField(const StatusDef& status, std::string_view key)
{
    if (key == "name")
        return status.Name;
    if (key == "turns")
        return std::to_string(status.Turns);
    if (key == "stacks")
        return std::to_string(status.MaxStacks);
    if (key == "perTurn" && status.DamagePerTurn != 0)
        return std::to_string(status.DamagePerTurn);
    if (key == "dealt" && status.DamageDealtPercent != 0)
        return std::to_string(status.DamageDealtPercent);
    if (key == "taken" && status.DamageTakenPercent != 0)
        return std::to_string(status.DamageTakenPercent);
    return std::nullopt;
}

bool ScalesWithRank(const EffectDef& effect)
{
    return effect.Op == EffectOp::Damage || effect.Op == EffectOp::Reflect;
}

std::optional<std::string> EffectField(const TextScope& scope, const EffectDef& effect,
                                       std::string_view key)
{
    if (key == "power") {
        if (!effect.Power.has_value())
            return std::nullopt;
        const i32 bonus = ScalesWithRank(effect) ? scope.RankBonus : 0;
        return std::to_string(*effect.Power + bonus);
    }
    if (key == "amount")
        return Number(effect.Amount);
    if (key == "percent")
        return Number(effect.Percent);
    if (key == "per")
        return Number(effect.Per);
    if (key == "max")
        return Number(effect.Max);
    if (key == "turns")
        return Number(effect.Turns);
    if (key == "every")
        return Number(effect.Every);
    if (key == "stat")
        return StatName(scope, effect.Stat);
    if (key == "scaling")
        return StatName(scope, effect.Scaling);
    if (key == "ifTargetHas") {
        if (!effect.IfTargetHas.has_value())
            return std::nullopt;
        const StatusDef* needed = FindId(scope.Statuses, *effect.IfTargetHas);
        if (needed == nullptr)
            return std::nullopt;
        return needed->Name;
    }
    if (!effect.Status.has_value())
        return std::nullopt;
    const StatusDef* applied = FindId(scope.Statuses, *effect.Status);
    if (applied == nullptr)
        return std::nullopt;
    if (key == "status")
        return applied->Name;
    constexpr std::string_view kPrefix = "status.";
    if (key.substr(0, kPrefix.size()) == kPrefix)
        return StatusField(*applied, key.substr(kPrefix.size()));
    return std::nullopt;
}

std::optional<std::string> SkillField(const TextScope& scope, std::string_view key)
{
    const SkillDef& skill = *scope.Skill;
    if (key == "name")
        return skill.Name;
    if (key == "school") {
        if (skill.School.empty())
            return std::nullopt;
        const SchoolDef* school = FindId(scope.Schools, skill.School);
        if (school == nullptr)
            return std::nullopt;
        return school->Name;
    }
    if (key == "cost")
        return std::to_string(skill.FocusCost);
    if (key == "windup" && skill.Windup > 0)
        return std::to_string(skill.Windup);
    const usize dot = key.find('.');
    if (dot == std::string_view::npos)
        return std::nullopt;
    const EffectDef* effect = skill.FindEffect(key.substr(0, dot));
    if (effect == nullptr)
        return std::nullopt;
    return EffectField(scope, *effect, key.substr(dot + 1));
}

// "an" before a vowel letter, "a" otherwise. The description still writes "a {paths}";
// ExpandText rewrites that article to match the first name. Later names carry their own.
bool NameTakesAn(std::string_view word)
{
    for (char code : word) {
        if (code == ' ')
            continue;
        if (code >= 'A' && code <= 'Z')
            code = static_cast<char>(code - 'A' + 'a');
        return code == 'a' || code == 'e' || code == 'i' || code == 'o' || code == 'u';
    }
    return false;
}

const char* ArticleFor(std::string_view word)
{
    return NameTakesAn(word) ? "an" : "a";
}

// The placeholder sits after a written "a " or "an ". Swap that word so it agrees with
// `following`. Any other ending is left alone.
void MatchArticle(std::string& written, std::string_view following)
{
    const bool an = NameTakesAn(following);
    if (written.size() >= 4 && written.compare(written.size() - 4, 4, " an ") == 0) {
        if (!an)
            written.replace(written.size() - 4, 4, " a ");
        return;
    }
    if (written.size() >= 3 && written.compare(written.size() - 3, 3, " a ") == 0 && an)
        written.replace(written.size() - 3, 3, " an ");
}

std::optional<std::string> ClassField(const TextScope& scope, std::string_view key)
{
    const ClassDef& klass = *scope.Class;
    if (key == "name")
        return klass.Name;
    if (klass.IsEvolution()) {
        if (key == "evolveLevel")
            return std::to_string(klass.EvolveLevel);
        if (key == "from") {
            const ClassDef* parent = FindId(scope.Classes, klass.EvolvesFrom);
            if (parent == nullptr)
                return std::nullopt;
            return parent->Name;
        }
        return std::nullopt;
    }
    // A base class with evolutions. The first name is bare ("Berserker") so the description's
    // "a " still reads "a Berserker". Each later name brings its own article ("or a Guardian",
    // "or an Elementalist"). The level counts only when every child shares it.
    std::string paths;
    i32 level = 0;
    bool seen = false;
    bool agreed = true;
    for (const ClassDef& child : scope.Classes) {
        if (child.EvolvesFrom != klass.Id)
            continue;
        // A meld is a System offer, not one of the guaranteed tracks the blurb names.
        if (child.Offer == EvolutionOffer::Meld)
            continue;
        if (!paths.empty()) {
            paths += " or ";
            paths += ArticleFor(child.Name);
            paths += " ";
        }
        paths += child.Name;
        if (!seen) {
            level = child.EvolveLevel;
            seen = true;
        } else if (child.EvolveLevel != level) {
            agreed = false;
        }
    }
    if (paths.empty())
        return std::nullopt;
    if (key == "paths")
        return paths;
    if (key == "pathLevel" && agreed)
        return std::to_string(level);
    return std::nullopt;
}

std::optional<std::string> EnemyField(const TextScope& scope, std::string_view key)
{
    const EnemyDef& enemy = *scope.Enemy;
    if (key == "name")
        return enemy.Name;
    if (key == "phaseAt" && enemy.PhaseAtPercent > 0)
        return std::to_string(enemy.PhaseAtPercent);
    if (enemy.SummonId.empty())
        return std::nullopt;
    if (key == "summon") {
        const EnemyDef* summoned = FindId(scope.Enemies, enemy.SummonId);
        if (summoned == nullptr)
            return std::nullopt;
        return summoned->Name;
    }
    if (key == "summonEvery")
        return std::to_string(enemy.SummonEvery);
    return std::nullopt;
}

std::optional<std::string> ItemField(const TextScope& scope, std::string_view key)
{
    const ItemDef& item = *scope.Item;
    if (key == "name")
        return item.Name;
    if (key == "value")
        return std::to_string(item.Value);
    if (key == "heal" && item.Heal > 0)
        return std::to_string(item.Heal);
    if (key == "focus" && item.Focus > 0)
        return std::to_string(item.Focus);
    return std::nullopt;
}

std::optional<std::string> Lookup(const TextScope& scope, std::string_view key)
{
    if (scope.Skill != nullptr)
        return SkillField(scope, key);
    if (scope.Status != nullptr)
        return StatusField(*scope.Status, key);
    if (scope.Class != nullptr)
        return ClassField(scope, key);
    if (scope.Enemy != nullptr)
        return EnemyField(scope, key);
    if (scope.Item != nullptr)
        return ItemField(scope, key);
    return std::nullopt;
}

bool ExpandText(std::string_view text, const TextScope& scope, std::string& out, std::string& why)
{
    out.clear();
    usize at = 0;
    while (at < text.size()) {
        const usize open = text.find_first_of("{}", at);
        if (open == std::string_view::npos) {
            out += text.substr(at);
            break;
        }
        out += text.substr(at, open - at);
        const usize close = text[open] == '{' ? text.find('}', open) : std::string_view::npos;
        if (close == std::string_view::npos) {
            why = "stray brace in \"" + std::string(text) + "\"";
            return false;
        }
        const std::string_view key = text.substr(open + 1, close - open - 1);
        const std::optional<std::string> replacement = Lookup(scope, key);
        if (!replacement.has_value()) {
            why = "unknown placeholder {" + std::string(key) + "}";
            return false;
        }
        if (key == "paths")
            MatchArticle(out, *replacement);
        out += *replacement;
        at = close + 1;
    }
    why.clear();
    return true;
}

TextScope CatalogOf(const Parsed& parsed)
{
    TextScope scope;
    scope.Stats = parsed.Stats;
    scope.Schools = parsed.Schools;
    scope.Statuses = parsed.Statuses;
    scope.Classes = parsed.Classes;
    scope.Enemies = parsed.Enemies;
    return scope;
}

TextScope CatalogOf(const Database& data)
{
    TextScope scope;
    scope.Stats = data.GetStats();
    scope.Schools = data.GetSchools();
    scope.Statuses = data.GetStatuses();
    scope.Classes = data.GetClasses();
    scope.Enemies = data.GetEnemies();
    return scope;
}

std::string ExpandOrRaw(std::string_view text, const TextScope& scope)
{
    std::string out;
    std::string why;
    if (!ExpandText(text, scope, out, why))
        return std::string(text);
    return out;
}

i32 RankBonusFor(i32 rank, i32 perRank)
{
    if (rank <= 1 || perRank <= 0)
        return 0;
    const i64 scaled = static_cast<i64>(rank - 1) * perRank;
    if (scaled > 9999)
        return 9999;
    return static_cast<i32>(scaled);
}

bool CheckText(const char* kind, const std::string& id, std::string_view text,
               const TextScope& scope, std::string& error)
{
    std::string out;
    std::string why;
    if (ExpandText(text, scope, out, why))
        return true;
    error = std::string(kind) + " " + Quote(id) + " description: " + why;
    return false;
}

bool CheckSkillText(const TextScope& base, const SkillDef& skill, std::string& error)
{
    TextScope scope = base;
    scope.Skill = &skill;
    return CheckText("skill", skill.Id, skill.Description, scope, error);
}

bool CheckGrants(const TextScope& base, const std::vector<SkillGrant>& grants, std::string& error)
{
    for (const SkillGrant& grant : grants) {
        if (!CheckSkillText(base, grant.Resolved, error))
            return false;
    }
    return true;
}

bool DescriptionsResolve(const Parsed& parsed, std::string& error)
{
    const TextScope base = CatalogOf(parsed);
    for (const SkillDef& skill : parsed.Skills) {
        if (!CheckSkillText(base, skill, error))
            return false;
    }
    for (const StatusDef& loaded : parsed.Statuses) {
        TextScope scope = base;
        scope.Status = &loaded;
        if (!CheckText("status", loaded.Id, loaded.Description, scope, error))
            return false;
    }
    for (const ClassDef& klass : parsed.Classes) {
        TextScope scope = base;
        scope.Class = &klass;
        if (!CheckText("class", klass.Id, klass.Description, scope, error))
            return false;
        if (!CheckGrants(base, klass.Skills, error) || !CheckGrants(base, klass.Passives, error))
            return false;
        for (const SkillPick& pick : klass.Picks) {
            if (!CheckGrants(base, pick.Options, error))
                return false;
        }
    }
    for (const EnemyDef& enemy : parsed.Enemies) {
        TextScope scope = base;
        scope.Enemy = &enemy;
        if (!CheckText("enemy", enemy.Id, enemy.Description, scope, error))
            return false;
        if (!CheckGrants(base, enemy.Skills, error))
            return false;
    }
    for (const ItemDef& item : parsed.Items) {
        TextScope scope = base;
        scope.Item = &item;
        if (!CheckText("item", item.Id, item.Description, scope, error))
            return false;
        if (!CheckGrants(base, item.Grants, error))
            return false;
    }
    return true;
}

// A rarity with UniquePerType may appear on one item of each slot. Slot is the item type.
bool CheckUniquePerType(const Parsed& parsed, std::string& error)
{
    for (const RarityDef& rarity : parsed.Rarities) {
        if (!rarity.UniquePerType)
            continue;
        for (usize later = 0; later < parsed.Items.size(); ++later) {
            const ItemDef& item = parsed.Items[later];
            if (item.Rarity != rarity.Id)
                continue;
            for (usize earlier = 0; earlier < later; ++earlier) {
                const ItemDef& prior = parsed.Items[earlier];
                if (prior.Rarity != rarity.Id || prior.Slot != item.Slot)
                    continue;
                error = "item " + Quote(item.Id) + ": rarity " + Quote(rarity.Id) +
                        " allows one item per slot, and " + Quote(prior.Id) + " is already slot " +
                        Quote(ToString(item.Slot));
                return false;
            }
        }
    }
    return true;
}

bool IdKnown(const Parsed& parsed, std::string_view id)
{
    return FindId(parsed.Skills, id) != nullptr || FindId(parsed.Statuses, id) != nullptr ||
           FindId(parsed.Maps, id) != nullptr || FindId(parsed.Items, id) != nullptr ||
           FindId(parsed.Enemies, id) != nullptr;
}

bool DeedKnown(const Parsed& parsed, const DeedDef& deed, const std::string& where,
               std::string& error)
{
    for (const DeedDef& part : deed.Parts) {
        if (!DeedKnown(parsed, part, where, error))
            return false;
    }
    if (deed.Op != DeedOp::Count || deed.Id.empty())
        return true;
    bool missing = false;
    if (deed.On == DeedOn::Kill)
        missing = FindId(parsed.Enemies, deed.Id) == nullptr;
    else if (deed.On == DeedOn::Skill)
        missing = FindId(parsed.Skills, deed.Id) == nullptr;
    else if (deed.On == DeedOn::Item)
        missing = FindId(parsed.Items, deed.Id) == nullptr;
    else if (deed.On == DeedOn::Class)
        missing = FindId(parsed.Classes, deed.Id) == nullptr;
    else if (deed.On == DeedOn::Title)
        missing = FindId(parsed.Titles, deed.Id) == nullptr;
    else if (deed.On == DeedOn::Mark) {
        missing = !IdKnown(parsed, deed.Id) && deed.Id != kHabitBlocked &&
                  deed.Id != kHabitHealed && deed.Id != kHabitDealt && deed.Id != kHabitStatus &&
                  deed.Id != kHabitFled && deed.Id != kHabitUntouched && deed.Id != kHabitClutch &&
                  deed.Id != kHabitGold && deed.Id != kHabitStep && deed.Id != kHabitRegion &&
                  deed.Id != kHabitHeavy && deed.Id != kHabitFinisher &&
                  deed.Id != kHabitDefensiveWin && deed.Id != kHabitAfflictedWin &&
                  deed.Id != kHabitAggressiveWin && deed.Id != kHabitHeavyCrush &&
                  deed.Id != kHabitMarkedKill;
    }
    if (!missing)
        return true;
    error = where + ": deed id " + Quote(deed.Id) + " does not exist";
    return false;
}

bool CrossCheck(const Parsed& parsed, std::string& error)
{
    for (const EffectDef& recipe : parsed.Effects) {
        if (recipe.IfTargetHas.has_value() &&
            FindId(parsed.Statuses, *recipe.IfTargetHas) == nullptr) {
            error = "effect " + Quote(recipe.Id) + ": 'ifTargetHas' status " +
                    Quote(*recipe.IfTargetHas) + " does not exist";
            return false;
        }
        if (!recipe.Status.has_value())
            continue;
        if (FindId(parsed.Statuses, *recipe.Status) == nullptr) {
            error = "effect " + Quote(recipe.Id) + ": status " + Quote(*recipe.Status) +
                    " does not exist";
            return false;
        }
    }
    for (const SkillDef& skill : parsed.Skills) {
        if (!StatusesExist(parsed, skill.Effects, "skill " + Quote(skill.Id), error))
            return false;
    }
    for (const ClassDef& klass : parsed.Classes) {
        const std::string classWhere = "class " + Quote(klass.Id);
        if (!GrantsKnown(parsed, klass.Skills, classWhere, error) ||
            !GrantsKnown(parsed, klass.Passives, classWhere, error))
            return false;
        if (!klass.Rarity.empty() && FindId(parsed.Rarities, klass.Rarity) == nullptr) {
            error = classWhere + ": rarity " + Quote(klass.Rarity) + " does not exist";
            return false;
        }
        if (klass.Offer == EvolutionOffer::Meld &&
            !DeedKnown(parsed, klass.Meld, classWhere, error))
            return false;
        if (klass.HasObserve && !DeedKnown(parsed, klass.Observe, classWhere, error))
            return false;
        for (const SystemSkillRule& rule : klass.SystemSkills) {
            if (!DeedKnown(parsed, rule.Deed, classWhere, error))
                return false;
            for (const ClassDef& other : parsed.Classes) {
                if (other.Id == klass.Id)
                    continue;
                for (const SystemSkillRule& prior : other.SystemSkills) {
                    if (prior.Id == rule.Id) {
                        error = classWhere + ": system skill " + Quote(rule.Id) +
                                " is also on " + Quote(other.Id);
                        return false;
                    }
                }
            }
        }
        for (const SkillPick& pick : klass.Picks) {
            if (!GrantsKnown(parsed, pick.Options, classWhere, error))
                return false;
        }
        if (!klass.IsEvolution()) {
            if (!CheckPickOptions(klass, nullptr, classWhere, error))
                return false;
            continue;
        }
        const ClassDef* parent = FindId(parsed.Classes, klass.EvolvesFrom);
        if (parent == nullptr) {
            error = classWhere + ": evolvesFrom " + Quote(klass.EvolvesFrom) + " does not exist";
            return false;
        }
        if (parent->IsEvolution()) {
            error = classWhere + ": evolvesFrom " + Quote(klass.EvolvesFrom) +
                    " is an evolution; evolve from the base class";
            return false;
        }
        if (!CheckPickOptions(klass, parent, classWhere, error))
            return false;
        for (const SkillGrant& grant : klass.Skills) {
            for (const SkillGrant& parentGrant : parent->Skills) {
                if (grant.Id == parentGrant.Id) {
                    error = classWhere + ": " + Quote(parent->Id) + " already has skill " +
                            Quote(grant.Id);
                    return false;
                }
            }
        }
        for (const SkillGrant& grant : klass.Passives) {
            for (const SkillGrant& parentGrant : parent->Passives) {
                if (grant.Id == parentGrant.Id) {
                    error = classWhere + ": " + Quote(parent->Id) + " already has passive " +
                            Quote(grant.Id);
                    return false;
                }
            }
        }
    }
    bool anyStarter = false;
    for (const ClassDef& base : parsed.Classes) {
        if (base.Starter)
            anyStarter = true;
    }
    if (!anyStarter) {
        error = "needs a starter class";
        return false;
    }
    for (const EnemyDef& enemy : parsed.Enemies) {
        const std::string enemyWhere = "enemy " + Quote(enemy.Id);
        if (!GrantsKnown(parsed, enemy.Skills, enemyWhere, error))
            return false;
        for (const std::string& patternId : enemy.Pattern) {
            bool listed = false;
            for (const SkillGrant& grant : enemy.Skills) {
                if (grant.Id == patternId)
                    listed = true;
            }
            if (!listed) {
                error = enemyWhere + ": pattern skill " + Quote(patternId) + " is not in skills";
                return false;
            }
        }
        if (!enemy.PhaseStatus.empty() && FindId(parsed.Statuses, enemy.PhaseStatus) == nullptr) {
            error = enemyWhere + ": status " + Quote(enemy.PhaseStatus) + " does not exist";
            return false;
        }
        if (!enemy.SummonId.empty() && FindId(parsed.Enemies, enemy.SummonId) == nullptr) {
            error = enemyWhere + ": summon " + Quote(enemy.SummonId) + " does not exist";
            return false;
        }
        for (const DropDef& drop : enemy.Drops) {
            if (FindId(parsed.Items, drop.Item) == nullptr) {
                error = enemyWhere + ": drop " + Quote(drop.Item) + " does not exist";
                return false;
            }
        }
    }
    for (const ItemDef& item : parsed.Items) {
        const std::string itemWhere = "item " + Quote(item.Id);
        if (!GrantsKnown(parsed, item.Grants, itemWhere, error))
            return false;
        if (FindId(parsed.Icons, item.Icon) == nullptr) {
            error = itemWhere + ": icon " + Quote(item.Icon) + " does not exist";
            return false;
        }
        if (FindId(parsed.Rarities, item.Rarity) == nullptr) {
            error = itemWhere + ": rarity " + Quote(item.Rarity) + " does not exist";
            return false;
        }
    }
    if (!CheckUniquePerType(parsed, error))
        return false;
    for (const TitleDef& title : parsed.Titles) {
        const std::string titleWhere = "title " + Quote(title.Id);
        if (!DeedKnown(parsed, title.Deed, titleWhere, error))
            return false;
    }
    for (const DialogueDef& talk : parsed.Dialogues) {
        const std::string talkWhere = "dialogue " + Quote(talk.Id);
        for (const TitleSenseLine& line : talk.Sense.Lines) {
            if (line.When != TitleSenseWhen::Deed)
                continue;
            if (!DeedKnown(parsed, line.WhenDeed, talkWhere, error))
                return false;
        }
    }
    for (const std::string& stocked : parsed.Shop.Stock) {
        if (FindId(parsed.Items, stocked) == nullptr) {
            error = "shop stock " + Quote(stocked) + " does not exist";
            return false;
        }
    }
    if (!parsed.Shop.Dialogue.empty() &&
        FindId(parsed.Dialogues, parsed.Shop.Dialogue) == nullptr) {
        error = "shop dialogue " + Quote(parsed.Shop.Dialogue) + " does not exist";
        return false;
    }
    if (!DescriptionsResolve(parsed, error))
        return false;
    for (const EncounterDef& encounter : parsed.Encounters) {
        if (static_cast<i32>(encounter.Enemies.size()) <= parsed.Rules.MaxFoes)
            continue;
        error = "encounter " + Quote(encounter.Id) + ": 'enemies' cannot list more than " +
                std::to_string(parsed.Rules.MaxFoes);
        return false;
    }
    return true;
}

// A map is at most this many tiles on a side. Coordinates in the file use the same cap.
constexpr i32 kMaxMapSpan = 256;

bool LoadTiles(const Json& root, Parsed& parsed, std::string& error)
{
    const auto list = root.find("tiles");
    if (list == root.end() || !list->is_array()) {
        error = "'tiles' must be a list";
        return false;
    }
    if (list->empty()) {
        error = "'tiles' must list at least one tile";
        return false;
    }
    for (const Json& entry : *list) {
        if (!entry.is_object()) {
            error = "tile entries must be objects";
            return false;
        }
        TileDef tile;
        if (!RequireString(entry, "id", tile.Id, error))
            return false;
        const std::string where = "tile " + Quote(tile.Id);
        if (!IsId(tile.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (FindId(parsed.Tiles, tile.Id) != nullptr) {
            error = where + ": there is another tile with this id";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"id", "solid", "color", "sheet"}, unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        const auto solid = entry.find("solid");
        if (solid == entry.end()) {
            error = where + ": 'solid' is required";
            return false;
        }
        if (!solid->is_boolean()) {
            error = where + ": 'solid' must be true or false";
            return false;
        }
        tile.Solid = solid->get<bool>();
        std::string color;
        if (!RequireString(entry, "color", color, error)) {
            error = where + ": " + error;
            return false;
        }
        std::string why;
        if (!ParseColor(color, tile.Red, tile.Green, tile.Blue, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!OptionalId(entry, "sheet", tile.Sheet, why)) {
            error = where + ": " + why;
            return false;
        }
        parsed.Tiles.push_back(std::move(tile));
    }
    return true;
}

bool ReadDangerMark(const Json& entry, const std::string& where, DangerMark& mark,
                     std::string& error)
{
    if (!entry.is_object()) {
        error = where + ": mark entries must be objects";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(entry, {"x", "y", "size"}, unknown)) {
        error = where + ": unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireInt(entry, "x", 0, 100, mark.X, error) ||
        !RequireInt(entry, "y", 0, 100, mark.Y, error) ||
        !RequireInt(entry, "size", 1, 100, mark.Size, error)) {
        error = where + ": " + error;
        return false;
    }
    return true;
}

bool ReadDangerSign(const Json& entry, const Parsed& parsed, i32 cap, DangerSign& sign,
                    std::string& error)
{
    if (!entry.is_object()) {
        error = "sign entries must be objects";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(entry, {"id", "kind", "at", "tile", "map", "text", "steps", "color", "marks"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireString(entry, "id", sign.Id, error))
        return false;
    const std::string where = "sign " + Quote(sign.Id);
    if (!IsId(sign.Id)) {
        error = where + ": id must be letters, digits and _, starting with a letter";
        return false;
    }
    std::string kind;
    if (!RequireString(entry, "kind", kind, error)) {
        error = where + ": " + error;
        return false;
    }
    if (kind == "tracks")
        sign.Kind = DangerSignKind::Tracks;
    else if (kind == "howl")
        sign.Kind = DangerSignKind::Howl;
    else if (kind == "hint")
        sign.Kind = DangerSignKind::Hint;
    else {
        error = where + ": kind " + Quote(kind) + " must be \"tracks\", \"howl\", or \"hint\"";
        return false;
    }
    if (!RequireInt(entry, "at", 0, cap, sign.At, error)) {
        error = where + ": " + error;
        return false;
    }
    std::string why;
    if (!OptionalId(entry, "tile", sign.Tile, why)) {
        error = where + ": " + why;
        return false;
    }
    if (!sign.Tile.empty() && FindId(parsed.Tiles, sign.Tile) == nullptr) {
        error = where + ": tile " + Quote(sign.Tile) + " does not exist";
        return false;
    }
    if (!OptionalId(entry, "map", sign.Map, why)) {
        error = where + ": " + why;
        return false;
    }
    if (sign.Kind == DangerSignKind::Tracks) {
        if (!OptionalString(entry, "text", sign.Text, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!Absent(entry, "steps", where, error))
            return false;
    } else {
        if (!RequireString(entry, "text", sign.Text, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!Absent(entry, "marks", where, error) || !Absent(entry, "color", where, error))
            return false;
    }
    if (!sign.Text.empty() && sign.Text.size() > 32) {
        error = where + ": text must be 32 characters or fewer";
        return false;
    }
    if (sign.Kind == DangerSignKind::Howl) {
        if (!RequireInt(entry, "steps", 1, 99, sign.Steps, error)) {
            error = where + ": " + error;
            return false;
        }
    } else if (!Absent(entry, "steps", where, error)) {
        return false;
    }
    if (sign.Kind != DangerSignKind::Tracks)
        return true;
    const auto marks = entry.find("marks");
    if (marks != entry.end()) {
        if (!marks->is_array()) {
            error = where + ": 'marks' must be a list";
            return false;
        }
        for (const Json& markEntry : *marks) {
            DangerMark mark;
            if (!ReadDangerMark(markEntry, where, mark, error))
                return false;
            sign.Marks.push_back(mark);
        }
    }
    if (!sign.Marks.empty()) {
        std::string color;
        if (!RequireString(entry, "color", color, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!ParseColor(color, sign.Red, sign.Green, sign.Blue, why)) {
            error = where + ": " + why;
            return false;
        }
        sign.HasColor = true;
    } else if (!Absent(entry, "color", where, error)) {
        return false;
    }
    if (sign.Text.empty() && sign.Marks.empty()) {
        error = where + ": a tracks sign needs text or marks";
        return false;
    }
    return true;
}

bool LoadDanger(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("danger");
    if (body == root.end() || !body->is_object()) {
        error = "'danger' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"cap", "graceSteps", "curve", "cueJoin", "paused", "ratings", "tables", "hints",
                    "signs"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    DangerRules rules;
    if (!RequireInt(*body, "cap", 1, 10000, rules.Cap, error) ||
        !RequireInt(*body, "graceSteps", 0, 99, rules.GraceSteps, error))
        return false;
    std::string curve;
    if (!RequireString(*body, "curve", curve, error))
        return false;
    if (curve == "linear")
        rules.Curve = DangerCurve::Linear;
    else if (curve == "square")
        rules.Curve = DangerCurve::Square;
    else {
        error = "'curve' must be \"linear\" or \"square\"";
        return false;
    }
    rules.CueJoin = std::string(kDefaultCueJoin);
    std::string join;
    if (!OptionalString(*body, "cueJoin", join, error))
        return false;
    if (!join.empty()) {
        if (join.size() > 8) {
            error = "'cueJoin' must be 8 characters or fewer";
            return false;
        }
        rules.CueJoin = std::move(join);
    }
    if (!OptionalString(*body, "paused", rules.PauseText, error))
        return false;
    if (rules.PauseText.size() > 24) {
        error = "'paused' must be 24 characters or fewer";
        return false;
    }

    const auto ratings = body->find("ratings");
    if (ratings == body->end() || !ratings->is_array()) {
        error = "'ratings' must be a list";
        return false;
    }
    for (const Json& entry : *ratings) {
        if (!entry.is_object()) {
            error = "rating entries must be objects";
            return false;
        }
        if (!AllowKeys(entry, {"tile", "rating"}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        DangerRating rating;
        if (!RequireString(entry, "tile", rating.Tile, error))
            return false;
        const std::string where = "rating " + Quote(rating.Tile);
        if (!IsId(rating.Tile)) {
            error = where + ": tile must be letters, digits and _, starting with a letter";
            return false;
        }
        if (FindId(parsed.Tiles, rating.Tile) == nullptr) {
            error = where + ": tile " + Quote(rating.Tile) + " does not exist";
            return false;
        }
        for (const DangerRating& older : rules.Ratings) {
            if (older.Tile == rating.Tile) {
                error = where + ": this tile already has a rating";
                return false;
            }
        }
        if (!RequireInt(entry, "rating", 0, rules.Cap, rating.Rating, error)) {
            error = where + ": " + error;
            return false;
        }
        rules.Ratings.push_back(std::move(rating));
    }

    const auto hints = body->find("hints");
    if (hints != body->end()) {
        if (!hints->is_array()) {
            error = "'hints' must be a list";
            return false;
        }
        for (const Json& entry : *hints) {
            if (!entry.is_object()) {
                error = "hint entries must be objects";
                return false;
            }
            if (!AllowKeys(entry, {"at", "text"}, unknown)) {
                error = "unknown field " + Quote(unknown);
                return false;
            }
            DangerHint hint;
            if (!RequireInt(entry, "at", 0, rules.Cap, hint.At, error))
                return false;
            if (!RequireString(entry, "text", hint.Text, error))
                return false;
            if (hint.Text.size() > 24) {
                error = "hint text must be 24 characters or fewer";
                return false;
            }
            rules.Hints.push_back(std::move(hint));
        }
    }

    const auto signs = body->find("signs");
    if (signs != body->end()) {
        if (!signs->is_array()) {
            error = "'signs' must be a list";
            return false;
        }
        for (const Json& entry : *signs) {
            DangerSign sign;
            if (!ReadDangerSign(entry, parsed, rules.Cap, sign, error))
                return false;
            for (const DangerSign& older : rules.Signs) {
                if (older.Id == sign.Id) {
                    error = "sign " + Quote(sign.Id) + ": there is another sign with this id";
                    return false;
                }
            }
            rules.Signs.push_back(std::move(sign));
        }
    }

    const auto tables = body->find("tables");
    if (tables == body->end() || !tables->is_array()) {
        error = "'tables' must be a list";
        return false;
    }
    for (const Json& entry : *tables) {
        if (!entry.is_object()) {
            error = "table entries must be objects";
            return false;
        }
        if (!AllowKeys(entry, {"id", "map", "tile", "rows"}, unknown)) {
            error = "unknown field " + Quote(unknown);
            return false;
        }
        DangerTable table;
        if (!RequireString(entry, "id", table.Id, error))
            return false;
        const std::string where = "table " + Quote(table.Id);
        if (!IsId(table.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        for (const DangerTable& older : rules.Tables) {
            if (older.Id == table.Id) {
                error = where + ": there is another table with this id";
                return false;
            }
        }
        std::string why;
        if (!OptionalId(entry, "map", table.Map, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!RequireString(entry, "tile", table.Tile, error)) {
            error = where + ": " + error;
            return false;
        }
        if (!IsId(table.Tile) || FindId(parsed.Tiles, table.Tile) == nullptr) {
            error = where + ": tile " + Quote(table.Tile) + " does not exist";
            return false;
        }
        for (const DangerTable& older : rules.Tables) {
            if (older.Tile == table.Tile && older.Map == table.Map) {
                error = where + ": this map and tile already have a table";
                return false;
            }
        }
        const auto rows = entry.find("rows");
        if (rows == entry.end() || !rows->is_array() || rows->empty()) {
            error = where + ": 'rows' must list at least one encounter";
            return false;
        }
        for (const Json& rowEntry : *rows) {
            if (!rowEntry.is_object()) {
                error = where + ": row entries must be objects";
                return false;
            }
            if (!AllowKeys(rowEntry, {"encounter", "weight"}, unknown)) {
                error = where + ": unknown field " + Quote(unknown);
                return false;
            }
            DangerRow row;
            if (!RequireString(rowEntry, "encounter", row.Encounter, error)) {
                error = where + ": " + error;
                return false;
            }
            if (!IsId(row.Encounter) || FindId(parsed.Encounters, row.Encounter) == nullptr) {
                error = where + ": encounter " + Quote(row.Encounter) + " does not exist";
                return false;
            }
            if (!RequireInt(rowEntry, "weight", 1, 999, row.Weight, error)) {
                error = where + ": " + error;
                return false;
            }
            table.Rows.push_back(std::move(row));
        }
        rules.Tables.push_back(std::move(table));
    }

    parsed.Danger = std::move(rules);
    return true;
}

std::string Coord(MapTile tile)
{
    return std::to_string(tile.X) + "," + std::to_string(tile.Y);
}

bool SameTile(MapTile left, MapTile right)
{
    return left.X == right.X && left.Y == right.Y;
}

bool ReadCoord(const Json& object, MapTile& out, std::string& error)
{
    if (!object.is_object()) {
        error = "must be an object with x and y";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(object, {"x", "y"}, unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireInt(object, "x", 0, kMaxMapSpan - 1, out.X, error) ||
        !RequireInt(object, "y", 0, kMaxMapSpan - 1, out.Y, error))
        return false;
    return true;
}

bool RequireTile(const Json& object, const char* key, MapTile& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end()) {
        error = std::string("'") + key + "' is required";
        return false;
    }
    if (!ReadCoord(*it, out, error)) {
        error = std::string("'") + key + "' " + error;
        return false;
    }
    return true;
}

bool OptionalList(const Json& object, const char* key, const Json*& out, std::string& error)
{
    out = nullptr;
    const auto it = object.find(key);
    if (it == object.end())
        return true;
    if (!it->is_array()) {
        error = std::string("'") + key + "' must be a list";
        return false;
    }
    out = &(*it);
    return true;
}

struct LegendGlyph {
    char Glyph = 0;
    std::string Tile;
};

bool LoadLegend(const Json& body, const Parsed& parsed, std::vector<LegendGlyph>& legend,
                std::string& error)
{
    const auto legendJson = body.find("legend");
    if (legendJson == body.end() || !legendJson->is_object()) {
        error = "'legend' must be an object";
        return false;
    }
    if (legendJson->empty()) {
        error = "'legend' must name at least one character";
        return false;
    }
    for (auto it = legendJson->begin(); it != legendJson->end(); ++it) {
        const std::string key = it.key();
        if (key.size() != 1) {
            error = "legend key " + Quote(key) + " must be one character";
            return false;
        }
        const unsigned char glyph = static_cast<unsigned char>(key[0]);
        if (glyph < 32 || glyph > 126) {
            error = "legend key must be one printable character";
            return false;
        }
        if (!it->is_string()) {
            error = "legend " + Quote(key) + " must be a tile id";
            return false;
        }
        const std::string tileId = it->get<std::string>();
        if (FindId(parsed.Tiles, tileId) == nullptr) {
            error = "legend " + Quote(key) + ": tile " + Quote(tileId) + " does not exist";
            return false;
        }
        LegendGlyph entry;
        entry.Glyph = static_cast<char>(glyph);
        entry.Tile = tileId;
        legend.push_back(std::move(entry));
    }
    return true;
}

const LegendGlyph* FindGlyph(const std::vector<LegendGlyph>& legend, char glyph)
{
    for (const LegendGlyph& entry : legend) {
        if (entry.Glyph == glyph)
            return &entry;
    }
    return nullptr;
}

bool LoadRows(const Json& body, const std::vector<LegendGlyph>& legend, MapDef& map,
              std::string& error)
{
    const auto rows = body.find("rows");
    if (rows == body.end() || !rows->is_array()) {
        error = "'rows' must be a list";
        return false;
    }
    if (rows->empty()) {
        error = "'rows' must list at least one row";
        return false;
    }
    if (rows->size() > static_cast<usize>(kMaxMapSpan)) {
        error = "'rows' is taller than " + std::to_string(kMaxMapSpan);
        return false;
    }
    std::vector<std::string> lines;
    lines.reserve(rows->size());
    for (usize index = 0; index < rows->size(); ++index) {
        const Json& row = (*rows)[index];
        if (!row.is_string()) {
            error = "rows[" + std::to_string(index) + "] must be a string";
            return false;
        }
        lines.push_back(row.get<std::string>());
    }
    if (lines[0].empty()) {
        error = "rows[0] must not be empty";
        return false;
    }
    if (lines[0].size() > static_cast<usize>(kMaxMapSpan)) {
        error = "rows[0] is wider than " + std::to_string(kMaxMapSpan);
        return false;
    }
    const usize width = lines[0].size();
    for (usize index = 1; index < lines.size(); ++index) {
        if (lines[index].size() != width) {
            error = "rows[" + std::to_string(index) + "]: width " +
                    std::to_string(lines[index].size()) + " does not match width " +
                    std::to_string(width);
            return false;
        }
    }
    map.Width = static_cast<i32>(width);
    map.Height = static_cast<i32>(lines.size());
    map.Cells.reserve(width * lines.size());
    for (usize y = 0; y < lines.size(); ++y) {
        for (usize x = 0; x < width; ++x) {
            const char glyph = lines[y][x];
            const LegendGlyph* found = FindGlyph(legend, glyph);
            if (found == nullptr) {
                const std::string shown(1, glyph);
                error = "rows[" + std::to_string(y) + "] column " + std::to_string(x) + ": " +
                        Quote(shown) + " is not in the legend";
                return false;
            }
            map.Cells.push_back(found->Tile);
        }
    }
    return true;
}

// `why` is a sentence fragment: "2,1 is outside the map" or "0,0 is solid tile 'wall'".
bool Walkable(const Parsed& parsed, const MapDef& map, MapTile tile, std::string& why)
{
    if (!map.InBounds(tile.X, tile.Y)) {
        why = Coord(tile) + " is outside the map";
        return false;
    }
    const std::string* cell = map.Cell(tile.X, tile.Y);
    if (cell == nullptr) {
        why = Coord(tile) + " is outside the map";
        return false;
    }
    const TileDef* def = FindId(parsed.Tiles, *cell);
    if (def == nullptr) {
        why = "tile " + Quote(*cell) + " does not exist";
        return false;
    }
    if (def->Solid) {
        why = Coord(tile) + " is solid tile " + Quote(def->Id);
        return false;
    }
    return true;
}

// A rest point may share the start. Every other marker needs a tile of its own.
bool MarkerFree(const MapDef& map, MapTile tile, bool restOnStart, std::string& why)
{
    if (!restOnStart && SameTile(map.Start, tile)) {
        why = "tile " + Coord(tile) + " is the start";
        return false;
    }
    for (const MapSpawn& spawn : map.Spawns) {
        if (SameTile(spawn.Tile, tile)) {
            why = "tile " + Coord(tile) + " already has spawn " + Quote(spawn.Id);
            return false;
        }
    }
    for (const MapLink& link : map.Links) {
        if (SameTile(link.Tile, tile)) {
            why = "tile " + Coord(tile) + " already has a link";
            return false;
        }
    }
    for (const MapPoint& point : map.Points) {
        if (SameTile(point.Tile, tile)) {
            why = "tile " + Coord(tile) + " already has a " + std::string(ToString(point.Kind));
            return false;
        }
    }
    return true;
}

bool SpawnIdFree(const Parsed& parsed, const MapDef& map, std::string_view id)
{
    if (map.FindSpawn(id) != nullptr)
        return false;
    for (const MapDef& other : parsed.Maps) {
        if (other.FindSpawn(id) != nullptr)
            return false;
    }
    return true;
}

bool ParsePointKind(std::string_view text, MapPointKind& out)
{
    if (text == "talk")
        out = MapPointKind::Talk;
    else if (text == "shop")
        out = MapPointKind::Shop;
    else if (text == "rest")
        out = MapPointKind::Rest;
    else
        return false;
    return true;
}

bool LoadSpawns(const Json& body, const Parsed& parsed, MapDef& map, std::string& error)
{
    const Json* spawns = nullptr;
    if (!OptionalList(body, "spawns", spawns, error))
        return false;
    if (spawns == nullptr)
        return true;
    for (const Json& entry : *spawns) {
        if (!entry.is_object()) {
            error = "spawn entries must be objects";
            return false;
        }
        MapSpawn spawn;
        if (!RequireString(entry, "id", spawn.Id, error))
            return false;
        const std::string where = "spawn " + Quote(spawn.Id);
        if (!IsId(spawn.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        if (!SpawnIdFree(parsed, map, spawn.Id)) {
            error = where + ": there is another spawn with this id";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"id", "tile", "encounter", "once", "noFlee", "mover", "aura"},
                       unknown)) {
            error = where + ": unknown field " + Quote(unknown);
            return false;
        }
        std::string why;
        if (!RequireTile(entry, "tile", spawn.Tile, why) ||
            !Walkable(parsed, map, spawn.Tile, why) || !MarkerFree(map, spawn.Tile, false, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!RequireString(entry, "encounter", spawn.Encounter, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!IsId(spawn.Encounter)) {
            error = where + ": 'encounter' must be an id";
            return false;
        }
        if (FindId(parsed.Encounters, spawn.Encounter) == nullptr) {
            error = where + ": encounter " + Quote(spawn.Encounter) + " does not exist";
            return false;
        }
        if (!OptionalBool(entry, "once", spawn.Once, why) ||
            !OptionalBool(entry, "noFlee", spawn.NoFlee, why)) {
            error = where + ": " + why;
            return false;
        }
        if (entry.contains("mover")) {
            const Json& mover = entry["mover"];
            if (!mover.is_object()) {
                error = where + ": 'mover' must be an object";
                return false;
            }
            std::string moverUnknown;
            if (!AllowKeys(mover, {"behavior"}, moverUnknown)) {
                error = where + ": 'mover' unknown field " + Quote(moverUnknown);
                return false;
            }
            std::string whyBehavior;
            if (!RequireString(mover, "behavior", spawn.Mover.Behavior, whyBehavior)) {
                error = where + ": 'mover' " + whyBehavior;
                return false;
            }
            if (!IsId(spawn.Mover.Behavior)) {
                error = where + ": 'mover.behavior' must be an id";
                return false;
            }
            if (FindId(parsed.Movers, spawn.Mover.Behavior) == nullptr) {
                error = where + ": behavior " + Quote(spawn.Mover.Behavior) + " does not exist";
                return false;
            }
            spawn.Mover.Listed = true;
        }
        if (entry.contains("aura")) {
            const Json& aura = entry["aura"];
            if (!aura.is_object()) {
                error = where + ": 'aura' must be an object";
                return false;
            }
            std::string auraUnknown;
            if (!AllowKeys(aura, {"radius", "status"}, auraUnknown)) {
                error = where + ": 'aura' unknown field " + Quote(auraUnknown);
                return false;
            }
            std::string whyAura;
            if (!RequireInt(aura, "radius", 0, kMaxMapSpan - 1, spawn.Aura.Radius, whyAura)) {
                error = where + ": 'aura.radius' " + whyAura;
                return false;
            }
            if (!RequireString(aura, "status", spawn.Aura.Status, whyAura)) {
                error = where + ": 'aura' " + whyAura;
                return false;
            }
            if (!IsId(spawn.Aura.Status)) {
                error = where + ": 'aura.status' must be an id";
                return false;
            }
            if (FindId(parsed.Statuses, spawn.Aura.Status) == nullptr) {
                error = where + ": status " + Quote(spawn.Aura.Status) + " does not exist";
                return false;
            }
            spawn.Aura.Listed = true;
        }
        map.Spawns.push_back(std::move(spawn));
    }
    return true;
}

bool LoadLinks(const Json& body, const Parsed& parsed, MapDef& map, std::string& error)
{
    const Json* links = nullptr;
    if (!OptionalList(body, "links", links, error))
        return false;
    if (links == nullptr)
        return true;
    for (const Json& entry : *links) {
        if (!entry.is_object()) {
            error = "link entries must be objects";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"tile", "map", "arrival"}, unknown)) {
            error = "link: unknown field " + Quote(unknown);
            return false;
        }
        MapLink link;
        std::string why;
        if (!RequireTile(entry, "tile", link.Tile, why)) {
            error = "link: " + why;
            return false;
        }
        const std::string where = "link at " + Coord(link.Tile);
        if (!Walkable(parsed, map, link.Tile, why) || !MarkerFree(map, link.Tile, false, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!RequireString(entry, "map", link.Map, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!IsId(link.Map)) {
            error = where + ": 'map' must be an id";
            return false;
        }
        // The target may be a file that has not been read yet. CheckMapLinks resolves it.
        if (!RequireTile(entry, "arrival", link.Arrival, why)) {
            error = where + ": " + why;
            return false;
        }
        map.Links.push_back(std::move(link));
    }
    return true;
}

bool LoadPoints(const Json& body, const Parsed& parsed, MapDef& map, std::string& error)
{
    const Json* points = nullptr;
    if (!OptionalList(body, "points", points, error))
        return false;
    if (points == nullptr)
        return true;
    for (const Json& entry : *points) {
        if (!entry.is_object()) {
            error = "point entries must be objects";
            return false;
        }
        std::string kindText;
        if (!RequireString(entry, "kind", kindText, error))
            return false;
        MapPoint point;
        if (!ParsePointKind(kindText, point.Kind)) {
            error = "unknown point kind " + Quote(kindText);
            return false;
        }
        std::string unknown;
        const bool talk = point.Kind == MapPointKind::Talk;
        const bool keysOk = talk ? AllowKeys(entry, {"kind", "tile", "dialogue"}, unknown)
                                 : AllowKeys(entry, {"kind", "tile"}, unknown);
        if (!keysOk) {
            error = std::string(ToString(point.Kind)) + ": unknown field " + Quote(unknown);
            return false;
        }
        std::string why;
        if (!RequireTile(entry, "tile", point.Tile, why)) {
            error = std::string(ToString(point.Kind)) + ": " + why;
            return false;
        }
        const std::string where = std::string(ToString(point.Kind)) + " at " + Coord(point.Tile);
        const bool rest = point.Kind == MapPointKind::Rest;
        if (!Walkable(parsed, map, point.Tile, why) ||
            !MarkerFree(map, point.Tile, rest, why)) {
            error = where + ": " + why;
            return false;
        }
        if (talk) {
            if (!RequireString(entry, "dialogue", point.Dialogue, why)) {
                error = where + ": " + why;
                return false;
            }
            if (!IsId(point.Dialogue)) {
                error = where + ": 'dialogue' must be an id";
                return false;
            }
            if (FindId(parsed.Dialogues, point.Dialogue) == nullptr) {
                error = where + ": dialogue " + Quote(point.Dialogue) + " does not exist";
                return false;
            }
        }
        map.Points.push_back(std::move(point));
    }
    return true;
}

// A cell the new prop would block, and that a hero, a foe, or a door already uses.
bool PropCellTaken(const MapDef& map, i32 x, i32 y, std::string& why)
{
    MapTile tile;
    tile.X = x;
    tile.Y = y;
    const std::string where = Coord(tile);
    if (SameTile(map.Start, tile)) {
        why = where + " is the start";
        return true;
    }
    for (const MapSpawn& spawn : map.Spawns) {
        if (SameTile(spawn.Tile, tile)) {
            why = where + " already has spawn " + Quote(spawn.Id);
            return true;
        }
    }
    for (const MapLink& link : map.Links) {
        if (SameTile(link.Tile, tile)) {
            why = where + " already has a link";
            return true;
        }
    }
    for (const MapPoint& point : map.Points) {
        if (SameTile(point.Tile, tile)) {
            why = where + " already has a " + std::string(ToString(point.Kind));
            return true;
        }
    }
    for (const MapProp& other : map.Props) {
        if (MapPropBlocks(other, x, y)) {
            why = where + " is inside prop " + Quote(other.Id);
            return true;
        }
    }
    return false;
}

bool ReadOpenSpan(const Json& entry, MapSpan& span, std::string& error)
{
    if (!entry.is_object()) {
        error = "entries must be objects";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(entry, {"x", "y", "w", "h"}, unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    if (!RequireInt(entry, "x", 0, kMaxMapSpan - 1, span.X, error) ||
        !RequireInt(entry, "y", 0, kMaxMapSpan - 1, span.Y, error))
        return false;
    span.Width = 1;
    span.Height = 1;
    if (!OptionalInt(entry, "w", 1, kMaxMapSpan, span.Width, error) ||
        !OptionalInt(entry, "h", 1, kMaxMapSpan, span.Height, error))
        return false;
    return true;
}

bool OpenInside(const MapProp& prop, const MapSpan& hole)
{
    const i64 left = hole.X;
    const i64 top = hole.Y;
    const i64 right = left + hole.Width;
    const i64 bottom = top + hole.Height;
    const i64 propLeft = prop.Tile.X;
    const i64 propTop = prop.Tile.Y;
    const i64 propRight = propLeft + prop.Width;
    const i64 propBottom = propTop + prop.Height;
    return left >= propLeft && top >= propTop && right <= propRight && bottom <= propBottom;
}

bool LoadProps(const Json& body, MapDef& map, std::string& error)
{
    const Json* props = nullptr;
    if (!OptionalList(body, "props", props, error))
        return false;
    if (props == nullptr)
        return true;
    for (const Json& entry : *props) {
        if (!entry.is_object()) {
            error = "prop entries must be objects";
            return false;
        }
        std::string unknown;
        if (!AllowKeys(entry, {"id", "tile", "w", "h", "open"}, unknown)) {
            error = "prop: unknown field " + Quote(unknown);
            return false;
        }
        MapProp prop;
        if (!RequireString(entry, "id", prop.Id, error))
            return false;
        const std::string where = "prop " + Quote(prop.Id);
        if (!IsId(prop.Id)) {
            error = where + ": id must be letters, digits and _, starting with a letter";
            return false;
        }
        std::string why;
        if (!RequireTile(entry, "tile", prop.Tile, why)) {
            error = where + ": " + why;
            return false;
        }
        if (!map.InBounds(prop.Tile.X, prop.Tile.Y)) {
            error = where + ": " + Coord(prop.Tile) + " is outside the map";
            return false;
        }
        const bool hasWidth = entry.contains("w");
        const bool hasHeight = entry.contains("h");
        if (hasWidth != hasHeight) {
            error = where + ": name 'w' and 'h', or neither";
            return false;
        }
        if (hasWidth && (!RequireInt(entry, "w", 1, kMaxMapSpan, prop.Width, why) ||
                         !RequireInt(entry, "h", 1, kMaxMapSpan, prop.Height, why))) {
            error = where + ": " + why;
            return false;
        }
        const Json* holes = nullptr;
        if (!OptionalList(entry, "open", holes, why)) {
            error = where + ": " + why;
            return false;
        }
        if (holes != nullptr) {
            if (prop.Width < 1 || prop.Height < 1) {
                error = where + ": 'open' needs 'w' and 'h'";
                return false;
            }
            for (const Json& holeEntry : *holes) {
                MapSpan hole;
                if (!ReadOpenSpan(holeEntry, hole, why)) {
                    error = where + ": 'open' " + why;
                    return false;
                }
                if (!OpenInside(prop, hole)) {
                    error = where + ": open at " + std::to_string(hole.X) + "," +
                            std::to_string(hole.Y) + " is outside the footprint";
                    return false;
                }
                prop.Open.push_back(hole);
            }
        }
        if (prop.Width > 0 && prop.Height > 0) {
            const i64 right = static_cast<i64>(prop.Tile.X) + prop.Width;
            const i64 bottom = static_cast<i64>(prop.Tile.Y) + prop.Height;
            if (right > map.Width || bottom > map.Height) {
                error = where + ": footprint is outside the map";
                return false;
            }
            for (i32 y = prop.Tile.Y; y < prop.Tile.Y + prop.Height; ++y) {
                for (i32 x = prop.Tile.X; x < prop.Tile.X + prop.Width; ++x) {
                    if (!MapPropBlocks(prop, x, y))
                        continue;
                    if (PropCellTaken(map, x, y, why)) {
                        error = where + ": " + why;
                        return false;
                    }
                }
            }
        }
        map.Props.push_back(std::move(prop));
    }
    return true;
}

bool LoadMapFile(const Json& root, const std::string& stem, Parsed& parsed, std::string& error)
{
    const auto body = root.find("map");
    if (body == root.end() || !body->is_object()) {
        error = "'map' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"id", "hub", "rows", "legend", "start", "spawns", "links", "points", "props"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    MapDef map;
    if (!RequireString(*body, "id", map.Id, error))
        return false;
    if (!IsId(map.Id)) {
        error = "map id must be letters, digits and _, starting with a letter";
        return false;
    }
    if (map.Id != stem) {
        error = "id " + Quote(map.Id) + " does not match the file name";
        return false;
    }
    if (FindId(parsed.Maps, map.Id) != nullptr) {
        error = "there is another map with this id";
        return false;
    }
    if (!OptionalBool(*body, "hub", map.Hub, error))
        return false;
    if (map.Hub) {
        for (const MapDef& other : parsed.Maps) {
            if (other.Hub) {
                error = "hub is already set on " + Quote(other.Id);
                return false;
            }
        }
    }
    std::vector<LegendGlyph> legend;
    if (!LoadLegend(*body, parsed, legend, error) || !LoadRows(*body, legend, map, error))
        return false;
    std::string why;
    if (!RequireTile(*body, "start", map.Start, error))
        return false;
    if (!Walkable(parsed, map, map.Start, why)) {
        error = "start: " + why;
        return false;
    }
    if (!LoadSpawns(*body, parsed, map, error) || !LoadLinks(*body, parsed, map, error) ||
        !LoadPoints(*body, parsed, map, error) || !LoadProps(*body, map, error))
        return false;
    parsed.Maps.push_back(std::move(map));
    return true;
}

bool RequireColor(const Json& body, const char* key, UiRgb& out, std::string& error)
{
    std::string text;
    if (!RequireString(body, key, text, error))
        return false;
    std::string why;
    if (!ParseColor(text, out.Red, out.Green, out.Blue, why)) {
        error = std::string(key) + " " + why;
        return false;
    }
    return true;
}

bool LoadStyle(const Json& body, UiStyle& style, std::string& error)
{
    if (!RequireInt(body, "titleScale", 1, 8, style.TitleScale, error) ||
        !RequireInt(body, "bodyScale", 1, 8, style.BodyScale, error) ||
        !RequireInt(body, "detailScale", 1, 8, style.DetailScale, error) ||
        !RequireInt(body, "bannerScale", 1, 8, style.BannerScale, error) ||
        !RequireInt(body, "messageScale", 1, 8, style.MessageScale, error) ||
        !RequireInt(body, "lineGap", 0, 64, style.LineGap, error) ||
        !RequireInt(body, "groupGap", 0, 80, style.GroupGap, error) ||
        !RequireInt(body, "rowGap", 0, 64, style.RowGap, error) ||
        !RequireInt(body, "panelPad", 0, 80, style.PanelPad, error) ||
        !RequireInt(body, "barHeight", 4, 48, style.BarHeight, error) ||
        !RequireInt(body, "barWidth", 40, 800, style.BarWidth, error) ||
        !RequireInt(body, "hintClearance", 0, 80, style.HintClearance, error) ||
        !RequireInt(body, "messageMinMilliseconds", 0, 10000, style.MessageMinMilliseconds, error))
        return false;
    if (!RequireColor(body, "ink", style.Ink, error) ||
        !RequireColor(body, "dim", style.Dim, error) ||
        !RequireColor(body, "frame", style.Frame, error) ||
        !RequireColor(body, "panel", style.Panel, error) ||
        !RequireColor(body, "error", style.Error, error) ||
        !RequireColor(body, "hp", style.Hp, error) ||
        !RequireColor(body, "focus", style.Focus, error) ||
        !RequireColor(body, "mana", style.Mana, error) ||
        !RequireColor(body, "highlight", style.Highlight, error) ||
        !RequireColor(body, "figure", style.Figure, error) ||
        !RequireColor(body, "foe", style.Foe, error))
        return false;
    return true;
}

bool LoadBattleUi(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("battleUi");
    if (body == root.end() || !body->is_object()) {
        error = "'battleUi' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body,
                   {"titleScale", "bodyScale", "detailScale", "bannerScale", "messageScale",
                    "lineGap", "groupGap", "rowGap", "panelPad", "barHeight", "barWidth",
                    "hintClearance", "messageMinMilliseconds", "margin", "panelTop", "partyWidth",
                    "gutter", "bottomHeight", "bottomInset", "splitGap", "figureSize",
                    "turnPreview", "packScale", "hintX", "hintFromBottom", "ink", "dim", "frame",
                    "panel", "error", "hp",
                    "focus", "mana", "highlight", "figure", "foe"},
                   unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    BattleUi screen;
    if (!LoadStyle(*body, screen.Style, error))
        return false;
    if (!RequireInt(*body, "margin", 0, 200, screen.Margin, error) ||
        !RequireInt(*body, "panelTop", 0, 200, screen.PanelTop, error) ||
        !RequireInt(*body, "partyWidth", 200, 1600, screen.PartyWidth, error) ||
        !RequireInt(*body, "gutter", 0, 80, screen.Gutter, error) ||
        !RequireInt(*body, "bottomHeight", 48, 400, screen.BottomHeight, error) ||
        !RequireInt(*body, "bottomInset", 0, 80, screen.BottomInset, error) ||
        !RequireInt(*body, "splitGap", 0, 80, screen.SplitGap, error) ||
        !RequireInt(*body, "figureSize", 8, 64, screen.FigureSize, error) ||
        !RequireInt(*body, "turnPreview", 0, 8, screen.TurnPreview, error) ||
        !RequireInt(*body, "packScale", 1, 8, screen.PackScale, error) ||
        !RequireInt(*body, "hintX", 0, 400, screen.HintX, error) ||
        !RequireInt(*body, "hintFromBottom", 0, 200, screen.HintFromBottom, error))
        return false;
    parsed.BattleScreen = screen;
    return true;
}

bool LoadShopUi(const Json& root, Parsed& parsed, std::string& error)
{
    const auto body = root.find("shopUi");
    if (body == root.end() || !body->is_object()) {
        error = "'shopUi' must be an object";
        return false;
    }
    std::string unknown;
    if (!AllowKeys(*body, {"listRows", "iconScale", "detailLines", "columnGap"}, unknown)) {
        error = "unknown field " + Quote(unknown);
        return false;
    }
    ShopUi screen;
    if (!RequireInt(*body, "listRows", 3, 16, screen.ListRows, error) ||
        !RequireInt(*body, "iconScale", 1, 4, screen.IconScale, error) ||
        !RequireInt(*body, "detailLines", 1, 8, screen.DetailLines, error) ||
        !RequireInt(*body, "columnGap", 0, 80, screen.ColumnGap, error))
        return false;
    parsed.ShopScreen = screen;
    return true;
}

// Link targets are resolved here so a map may name another file that sorts later.
bool CheckMapLinks(const Parsed& parsed, std::string& error)
{
    for (const MapDef& map : parsed.Maps) {
        const std::string file = "maps/" + map.Id + ".json";
        for (const MapLink& link : map.Links) {
            const std::string where = "link at " + Coord(link.Tile);
            const MapDef* target = FindId(parsed.Maps, link.Map);
            if (target == nullptr) {
                error = Err(file, where, "map " + Quote(link.Map) + " does not exist");
                return false;
            }
            std::string why;
            if (!Walkable(parsed, *target, link.Arrival, why)) {
                error = Err(file, where, "arrival " + why);
                return false;
            }
        }
    }
    return true;
}

// A table or a sign may name a map. That map has to exist. Tile and encounter
// ids are checked while danger.json itself is read, before the map files.
bool CheckDangerMaps(const Parsed& parsed, std::string& error)
{
    for (const DangerTable& table : parsed.Danger.Tables) {
        if (table.Map.empty())
            continue;
        if (FindId(parsed.Maps, table.Map) == nullptr) {
            error = Err("danger.json", "table " + Quote(table.Id),
                        "map " + Quote(table.Map) + " does not exist");
            return false;
        }
    }
    for (const DangerSign& sign : parsed.Danger.Signs) {
        if (sign.Map.empty())
            continue;
        if (FindId(parsed.Maps, sign.Map) == nullptr) {
            error = Err("danger.json", "sign " + Quote(sign.Id),
                        "map " + Quote(sign.Map) + " does not exist");
            return false;
        }
    }
    return true;
}

bool ReadAll(const std::vector<std::filesystem::path>& files, Parsed& parsed,
             std::vector<FileTime>& times, std::string& error)
{
    // Stamp every file first, including ones we never parse because an earlier file failed.
    // The caller records these times, so a broken file is not read again until something changes.
    times.resize(files.size());
    for (usize i = 0; i < files.size(); ++i)
        times[i] = ReadStamp(files[i]);

    if (files.size() < std::size(kFileNames) + 1) {
        error = "internal: data file list";
        return false;
    }
    parsed.Directory = files[0].parent_path();

    using Loader = bool (*)(const Json&, Parsed&, std::string&);
    const Loader loaders[] = {LoadStats,   LoadEffects, LoadSchools,   LoadSkills,
                              LoadStatuses, LoadClasses, LoadTitles,   LoadEnemies,
                              LoadEncounters, LoadItems, LoadShop,     LoadCombat,
                              LoadProgress, LoadRarities, LoadTiles,   LoadDanger,
                              LoadWalk,     LoadMovers,   LoadControls, LoadPrompts,
                              LoadBattleUi, LoadShopUi};
    static_assert(std::size(loaders) == std::size(kFileNames));
    const char* names[] = {"stats.json",     "effects.json", "schools.json",   "skills.json",
                           "statuses.json",  "classes.json", "titles.json",    "enemies.json",
                           "encounters.json", "items.json",  "shop.json",      "combat.json",
                           "progress.json",  "rarities.json", "tiles.json",    "danger.json",
                           "walk.json",      "movers.json",  "input.json",     "prompts.json",
                           "battle_ui.json", "shop_ui.json"};
    static_assert(std::size(names) == std::size(kFileNames));

    for (usize i = 0; i < std::size(kFileNames); ++i) {
        std::string text;
        std::string why;
        if (!ReadText(files[i], text, why)) {
            error = Err(names[i], {}, why);
            return false;
        }
        Json root;
        if (!ParseRoot(text, root, why)) {
            error = Err(names[i], {}, why);
            return false;
        }
        std::string unknown;
        const char* allowedTop[] = {"stats",    "effects", "schools",   "skills",
                                    "statuses", "classes", "titles",    "enemies",
                                    "encounters", "items", "shop",      "combat",
                                    "progress", "rarities", "tiles",    "danger",
                                    "walk",     "movers",   "controls", "prompts",
                                    "battleUi", "shopUi"};
        static_assert(std::size(allowedTop) == std::size(kFileNames));
        const bool keysOk = std::string_view(names[i]) == "effects.json"
                                ? AllowKeys(root, {"better", "effects"}, unknown)
                            : std::string_view(names[i]) == "titles.json"
                                ? AllowKeys(root, {"sheet", "titles", "system"}, unknown)
                                : AllowKeys(root, {allowedTop[i]}, unknown);
        if (!keysOk) {
            error = Err(names[i], {}, "unknown field " + Quote(unknown));
            return false;
        }
        if (!loaders[i](root, parsed, why)) {
            error = Err(names[i], {}, why);
            return false;
        }
    }
    {
        std::string text;
        std::string why;
        const std::filesystem::path& iconPath = files[std::size(kFileNames)];
        if (!ReadText(iconPath, text, why)) {
            error = Err("icons_sheet.json", {}, why);
            return false;
        }
        Json iconRoot;
        if (!ParseRoot(text, iconRoot, why) || !LoadIconSheet(iconRoot, parsed, why)) {
            error = Err("icons_sheet.json", {}, why);
            return false;
        }
    }
    // Dialogue files come before maps, so a talk point can name a dialogue id.
    for (usize fileIndex = std::size(kFileNames) + 1; fileIndex < files.size(); ++fileIndex) {
        const std::filesystem::path& path = files[fileIndex];
        const std::string folder = path.parent_path().filename().string();
        const bool dialogue = folder == "dialogue";
        const bool map = folder == "maps";
        if (!dialogue && !map) {
            error = Err(path.filename().string(), {}, "internal: unexpected data file");
            return false;
        }
        const std::string fileName = folder + "/" + path.filename().string();
        std::string text;
        std::string why;
        if (!ReadText(path, text, why)) {
            error = Err(fileName, {}, why);
            return false;
        }
        Json root;
        if (!ParseRoot(text, root, why)) {
            error = Err(fileName, {}, why);
            return false;
        }
        std::string top;
        const char* topKey = dialogue ? "dialogue" : "map";
        if (!AllowKeys(root, {topKey}, top)) {
            error = Err(fileName, {}, "unknown field " + Quote(top));
            return false;
        }
        const bool loaded = dialogue ? LoadDialogueFile(root, path.stem().string(), parsed, why)
                                     : LoadMapFile(root, path.stem().string(), parsed, why);
        if (!loaded) {
            error = Err(fileName, {}, why);
            return false;
        }
    }
    std::string linkError;
    if (!CheckMapLinks(parsed, linkError)) {
        error = std::move(linkError);
        return false;
    }
    if (!CheckDangerMaps(parsed, linkError)) {
        error = std::move(linkError);
        return false;
    }
    std::string why;
    if (!CrossCheck(parsed, why)) {
        const char* file = "classes.json";
        if (why.compare(0, 6, "enemy ") == 0)
            file = "enemies.json";
        else if (why.compare(0, 10, "encounter ") == 0)
            file = "encounters.json";
        else if (why.compare(0, 6, "skill ") == 0)
            file = "skills.json";
        else if (why.compare(0, 7, "status ") == 0)
            file = "statuses.json";
        else if (why.compare(0, 7, "effect ") == 0)
            file = "effects.json";
        else if (why.compare(0, 5, "item ") == 0)
            file = "items.json";
        else if (why.compare(0, 6, "title ") == 0)
            file = "titles.json";
        else if (why.compare(0, 5, "shop ") == 0)
            file = "shop.json";
        error = Err(file, {}, why);
        return false;
    }
    return true;
}

// JSON files directly inside `directory/folderName`, sorted so a reload sees a stable
// order. A missing folder is an empty list: no talks, or no maps, still loads.
std::vector<std::filesystem::path> JsonInFolder(const std::filesystem::path& directory,
                                                const char* folderName)
{
    std::vector<std::filesystem::path> paths;
    const std::filesystem::path folder = directory / folderName;
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error))
        return paths;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator it(folder, error); !error && it != end;
         it.increment(error)) {
        std::error_code fileError;
        if (!it->is_regular_file(fileError) || fileError)
            continue;
        if (it->path().extension() != ".json")
            continue;
        paths.push_back(it->path());
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

} // namespace

Database::Database(std::filesystem::path directory) : m_Directory(std::move(directory))
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(m_Directory, error);
    if (!error)
        m_Directory = absolute;
    for (const char* name : kFileNames) {
        FileWatch watch;
        watch.Path = m_Directory / name;
        m_Watches.push_back(std::move(watch));
    }
    m_IconSheet = IconSheetFor(m_Directory);
    FileWatch icons;
    icons.Path = m_IconSheet;
    m_Watches.push_back(std::move(icons));
    // Dialogue first, then maps, matching the order ReadAll parses.
    const char* folders[] = {"dialogue", "maps"};
    for (const char* folder : folders) {
        for (const std::filesystem::path& path : JsonInFolder(m_Directory, folder)) {
            FileWatch watch;
            watch.Path = path;
            m_Watches.push_back(std::move(watch));
        }
    }
}

bool Database::RefreshFolderWatches()
{
    const std::vector<std::filesystem::path> dialogue = JsonInFolder(m_Directory, "dialogue");
    const std::vector<std::filesystem::path> maps = JsonInFolder(m_Directory, "maps");
    std::vector<std::filesystem::path> paths;
    paths.reserve(dialogue.size() + maps.size());
    for (const std::filesystem::path& path : dialogue)
        paths.push_back(path);
    for (const std::filesystem::path& path : maps)
        paths.push_back(path);
    const usize fixed = std::size(kFileNames) + 1;
    bool changed = m_Watches.size() != fixed + paths.size();
    if (!changed) {
        for (usize index = 0; index < paths.size(); ++index) {
            if (m_Watches[fixed + index].Path != paths[index])
                changed = true;
        }
    }
    if (!changed)
        return false;

    std::vector<FileWatch> next;
    next.reserve(fixed + paths.size());
    for (usize index = 0; index < fixed && index < m_Watches.size(); ++index)
        next.push_back(std::move(m_Watches[index]));
    for (const std::filesystem::path& path : paths) {
        FileWatch watch;
        watch.Path = path;
        bool known = false;
        for (const FileWatch& old : m_Watches) {
            if (old.Path == path) {
                watch = old;
                known = true;
                break;
            }
        }
        if (!known) {
            watch.Path = path;
            watch.Waiting = true;
            watch.Seen = std::nullopt;
        }
        next.push_back(std::move(watch));
    }
    m_Watches = std::move(next);
    return true;
}

void Database::NoteFailure(const DataError& error, DataError* out)
{
    if (out != nullptr)
        *out = error;
    if (error.Message == m_LastError)
        return;
    m_LastError = error.Message;
    LogMessage(m_LastError, true);
}

void Database::NoteSuccess(DataError* out)
{
    m_LastError.clear();
    if (out != nullptr)
        out->Message.clear();
    LogMessage("Loaded data revision " + std::to_string(m_Revision) + " from " +
                   m_Directory.string(),
               false);
}

void Database::ApplyTimes(const std::vector<FileTime>& times)
{
    for (usize i = 0; i < m_Watches.size() && i < times.size(); ++i) {
        m_Watches[i].Loaded = times[i];
        m_Watches[i].Seen = times[i];
        m_Watches[i].Waiting = false;
    }
}

bool Database::Load(DataError* error)
{
    std::vector<std::filesystem::path> files;
    files.reserve(m_Watches.size());
    for (const FileWatch& watch : m_Watches)
        files.push_back(watch.Path);

    Parsed parsed;
    std::vector<FileTime> times;
    std::string message;
    if (!ReadAll(files, parsed, times, message)) {
        DataError failed;
        failed.Message = std::move(message);
        NoteFailure(failed, error);
        ApplyTimes(times);
        return false;
    }

    m_Stats = std::move(parsed.Stats);
    m_Schools = std::move(parsed.Schools);
    m_Skills = std::move(parsed.Skills);
    m_Statuses = std::move(parsed.Statuses);
    m_Classes = std::move(parsed.Classes);
    m_Titles = std::move(parsed.Titles);
    m_TitleLabels = std::move(parsed.Sheet);
    m_System = std::move(parsed.System);
    m_Enemies = std::move(parsed.Enemies);
    m_Encounters = std::move(parsed.Encounters);
    m_Items = std::move(parsed.Items);
    m_Rarities = std::move(parsed.Rarities);
    m_Icons = std::move(parsed.Icons);
    m_Shop = std::move(parsed.Shop);
    m_Dialogues = std::move(parsed.Dialogues);
    m_Tiles = std::move(parsed.Tiles);
    m_Maps = std::move(parsed.Maps);
    m_Movers = std::move(parsed.Movers);
    m_Rules = parsed.Rules;
    m_Progress = std::move(parsed.Progress);
    m_Walk = parsed.Walk;
    m_Danger = std::move(parsed.Danger);
    m_Controls = std::move(parsed.Controls);
    m_Prompts = std::move(parsed.Prompts);
    m_BattleUi = parsed.BattleScreen;
    m_ShopUi = parsed.ShopScreen;
    m_HigherFields = std::move(parsed.HigherFields);
    m_LowerFields = std::move(parsed.LowerFields);
    ApplyTimes(times);
    ++m_Revision;
    NoteSuccess(error);
    return true;
}

u32 Database::CheckForChanges(DataError* error)
{
    const bool listingChanged = RefreshFolderWatches();
    if (listingChanged)
        m_ListingArmed = true;
    bool pending = false;
    bool stable = true;
    if (m_ListingArmed) {
        pending = true;
        if (listingChanged)
            stable = false;
    }
    for (FileWatch& watch : m_Watches) {
        const FileTime now = ReadStamp(watch.Path);
        if (!watch.Waiting) {
            if (now != watch.Loaded) {
                watch.Waiting = true;
                watch.Seen = now;
                pending = true;
                stable = false;
            }
        } else {
            pending = true;
            if (now != watch.Seen) {
                watch.Seen = now;
                stable = false;
            }
        }
    }
    if (!pending || !stable)
        return 0;
    m_ListingArmed = false;
    const u32 before = m_Revision;
    Load(error);
    return m_Revision != before ? 1u : 0u;
}

const StatDef* Database::FindStat(std::string_view id) const
{
    return FindId(m_Stats, id);
}

const SchoolDef* Database::FindSchool(std::string_view id) const
{
    return FindId(m_Schools, id);
}

const SkillDef* Database::FindSkill(std::string_view id) const
{
    return FindId(m_Skills, id);
}

const StatusDef* Database::FindStatus(std::string_view id) const
{
    return FindId(m_Statuses, id);
}

const ClassDef* Database::FindClass(std::string_view id) const
{
    return FindId(m_Classes, id);
}

const TitleDef* Database::FindTitle(std::string_view id) const
{
    return FindId(m_Titles, id);
}

const EnemyDef* Database::FindEnemy(std::string_view id) const
{
    return FindId(m_Enemies, id);
}

const EncounterDef* Database::FindEncounter(std::string_view id) const
{
    return FindId(m_Encounters, id);
}

const ItemDef* Database::FindItem(std::string_view id) const
{
    return FindId(m_Items, id);
}

const RarityDef* Database::FindRarity(std::string_view id) const
{
    return FindId(m_Rarities, id);
}

const IconDef* Database::FindIcon(std::string_view id) const
{
    return FindId(m_Icons, id);
}

const DialogueDef* Database::FindDialogue(std::string_view id) const
{
    return FindId(m_Dialogues, id);
}

const TileDef* Database::FindTile(std::string_view id) const
{
    return FindId(m_Tiles, id);
}

const MapDef* Database::FindMap(std::string_view id) const
{
    return FindId(m_Maps, id);
}

const MoverDef* Database::FindMover(std::string_view id) const
{
    return FindId(m_Movers, id);
}

MapSpawnRef Database::FindSpawn(std::string_view id) const
{
    MapSpawnRef ref;
    for (const MapDef& map : m_Maps) {
        const MapSpawn* spawn = map.FindSpawn(id);
        if (spawn == nullptr)
            continue;
        ref.Map = &map;
        ref.Spawn = spawn;
        return ref;
    }
    return ref;
}

std::vector<const ClassDef*> Database::EvolutionsOf(std::string_view baseId) const
{
    std::vector<const ClassDef*> out;
    for (const ClassDef& klass : m_Classes) {
        if (klass.EvolvesFrom == baseId)
            out.push_back(&klass);
    }
    return out;
}

std::vector<const ClassDef*> Database::Starters() const
{
    std::vector<const ClassDef*> out;
    for (const ClassDef& klass : m_Classes) {
        if (klass.Starter)
            out.push_back(&klass);
    }
    return out;
}

void CollectSkills(const Database& database, const ClassDef& klass, bool passives,
                   std::vector<const SkillDef*>& out)
{
    if (klass.IsEvolution()) {
        if (const ClassDef* parent = database.FindClass(klass.EvolvesFrom))
            CollectSkills(database, *parent, passives, out);
    }
    const std::vector<SkillGrant>& grants = passives ? klass.Passives : klass.Skills;
    for (const SkillGrant& grant : grants)
        out.push_back(&grant.Resolved);
}

std::vector<const SkillDef*> Database::ActiveSkills(const ClassDef& klass) const
{
    std::vector<const SkillDef*> out;
    CollectSkills(*this, klass, false, out);
    return out;
}

std::vector<const SkillDef*> Database::Passives(const ClassDef& klass) const
{
    std::vector<const SkillDef*> out;
    CollectSkills(*this, klass, true, out);
    return out;
}

std::vector<const SkillPick*> Database::PicksOf(const ClassDef& klass) const
{
    std::vector<const SkillPick*> out;
    if (klass.IsEvolution()) {
        if (const ClassDef* parent = FindClass(klass.EvolvesFrom))
            out = PicksOf(*parent);
    }
    for (const SkillPick& pick : klass.Picks)
        out.push_back(&pick);
    return out;
}

std::vector<HeroGrant> Database::HeroGrants(const ClassDef& klass,
                                            std::span<const std::string> wornItemIds,
                                            std::span<const std::string> pickedIds) const
{
    std::vector<HeroGrant> out;
    const auto add = [&](const SkillDef& skill, GrantSource source, const std::string& sourceId) {
        for (HeroGrant& held : out) {
            if (held.Skill.Id != skill.Id)
                continue;
            MergeSkill(held.Skill, skill, m_HigherFields, m_LowerFields);
            PushOrigin(held, source, sourceId);
            return;
        }
        HeroGrant created;
        created.Skill = skill;
        PushOrigin(created, source, sourceId);
        out.push_back(std::move(created));
    };
    for (const SkillDef* active : ActiveSkills(klass))
        add(*active, GrantSource::Class, klass.Id);
    for (const SkillPick* pick : PicksOf(klass)) {
        for (const SkillGrant& option : pick->Options) {
            for (const std::string& picked : pickedIds) {
                if (picked == option.Id)
                    add(option.Resolved, GrantSource::Class, klass.Id);
            }
        }
    }
    for (const SkillDef* passive : Passives(klass))
        add(*passive, GrantSource::Class, klass.Id);
    for (const std::string& wornId : wornItemIds) {
        const ItemDef* piece = FindItem(wornId);
        if (piece == nullptr)
            continue;
        for (const SkillGrant& listed : piece->Grants)
            add(listed.Resolved, GrantSource::Item, piece->Id);
    }
    return out;
}

StatBlock Scaled(const StatBlock& block, i32 factor)
{
    StatBlock out;
    out.Strength = block.Strength * factor;
    out.Intellect = block.Intellect * factor;
    out.Stamina = block.Stamina * factor;
    out.Defense = block.Defense * factor;
    out.Agility = block.Agility * factor;
    out.Will = block.Will * factor;
    return out;
}

StatBlock Database::StatsAt(const ClassDef& klass, i32 level) const
{
    if (level < kMinLevel)
        level = kMinLevel;
    if (level > kMaxLevel)
        level = kMaxLevel;
    if (klass.IsEvolution()) {
        const ClassDef* parent = FindClass(klass.EvolvesFrom);
        if (parent == nullptr)
            return {};
        if (level < klass.EvolveLevel)
            return StatsAt(*parent, level);
        StatBlock stats = StatsAt(*parent, klass.EvolveLevel);
        stats += klass.Bonus;
        stats += Scaled(klass.Growth, level - klass.EvolveLevel);
        return stats;
    }
    return klass.Stats + Scaled(klass.Growth, level - 1);
}

namespace {

EffectAim AimFor(const SkillDef& skill, const EffectDef& effect)
{
    if (effect.Aim.has_value())
        return *effect.Aim;
    if (skill.Target == SkillTarget::Self)
        return EffectAim::Self;
    if (skill.Target == SkillTarget::AllEnemies)
        return EffectAim::AllEnemies;
    return EffectAim::Target;
}

const char* AimWords(EffectAim aim)
{
    if (aim == EffectAim::Self)
        return "you";
    if (aim == EffectAim::AllEnemies)
        return "every enemy";
    if (aim == EffectAim::RandomEnemy)
        return "a random enemy";
    if (aim == EffectAim::LowestHpAlly)
        return "the most wounded ally";
    return "the marked enemy";
}

// Empty for an op that does not pick someone. Battle aims damage, a status, a stun, and a
// heal that names its own target. A guard and a heal with no target stay on the user, so
// they add no sentence.
std::string EffectSentence(const EffectDef& effect, EffectAim aim)
{
    if (effect.Op == EffectOp::Heal) {
        if (!effect.Aim.has_value() || aim == EffectAim::Self)
            return {};
        return std::string("Heals ") + AimWords(aim) + ".";
    }
    const char* verb = nullptr;
    if (effect.Op == EffectOp::Damage)
        verb = "Hits";
    else if (effect.Op == EffectOp::ApplyStatus)
        verb = "Afflicts";
    else if (effect.Op == EffectOp::StunIfWindingUp)
        verb = "Stuns";
    if (verb == nullptr)
        return {};
    return std::string(verb) + " " + AimWords(aim) + ".";
}

} // namespace

std::string Database::DescribeSkill(const SkillDef& skill, i32 rank) const
{
    TextScope scope = CatalogOf(*this);
    scope.Skill = &skill;
    scope.RankBonus = RankBonusFor(rank, m_Progress.PowerPerRank);
    std::string text = ExpandOrRaw(skill.Description, scope);
    for (const EffectDef& effect : skill.Effects) {
        const std::string sentence = EffectSentence(effect, AimFor(skill, effect));
        if (sentence.empty())
            continue;
        if (!text.empty())
            text += " ";
        text += sentence;
    }
    return text;
}

std::string Database::Describe(const ClassDef& def) const
{
    TextScope scope = CatalogOf(*this);
    scope.Class = &def;
    return ExpandOrRaw(def.Description, scope);
}

std::string Database::Describe(const EnemyDef& def) const
{
    TextScope scope = CatalogOf(*this);
    scope.Enemy = &def;
    return ExpandOrRaw(def.Description, scope);
}

std::string Database::Describe(const StatusDef& def) const
{
    TextScope scope = CatalogOf(*this);
    scope.Status = &def;
    return ExpandOrRaw(def.Description, scope);
}

std::string Database::Describe(const ItemDef& def) const
{
    TextScope scope = CatalogOf(*this);
    scope.Item = &def;
    return ExpandOrRaw(def.Description, scope);
}

} // namespace Ascension
