#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Emerald/Core/Defines.h"

// Typed definitions for the slice. The JSON files that fill these live under data/ and are
// read in Database.cpp; nothing in this header knows about a JSON library.

namespace Ascension {

// The six primaries every class, enemy and piece of gear is written in. These ids are the
// JSON keys. Adding a stat means a new field here and a matching entry in stats.json; the
// loader rejects either side getting ahead of the other. Focus is not a primary: it is a
// pool derived from stamina and intellect.
inline constexpr std::array<std::string_view, 6> kStatIds = {
    "strength", "intellect", "stamina", "defense", "agility", "will",
};

// A bundle of the six primaries. Missing keys in a bonus object are zero. Unknown keys are
// errors at load time, not zeros here.
struct StatBlock {
    i32 Strength = 0;
    i32 Intellect = 0;
    i32 Stamina = 0;
    i32 Defense = 0;
    i32 Agility = 0;
    i32 Will = 0;

    // 0 when `id` is not one of kStatIds.
    [[nodiscard]] i32 Get(std::string_view id) const;
    // False if `id` is not one of kStatIds (the block is unchanged).
    bool Set(std::string_view id, i32 value);

    StatBlock& operator+=(const StatBlock& other);
};

[[nodiscard]] StatBlock operator+(StatBlock left, const StatBlock& right);

// One row of stats.json: the display name for a stat id.
struct StatDef {
    std::string Id;
    std::string Name;
    // Sheet label (STR, INT, …). Empty means the screen uses Name.
    std::string Short;
    std::string Description;
};

enum class SkillKind : u8 { Active, Passive };

// Who an active skill is aimed at, as a default for its effects. Passives leave this at
// Enemy; it is not read. An effect's own aim wins when the effect sets one.
enum class SkillTarget : u8 { Self, Enemy, AllEnemies };

// Who one effect lands on. `target` is the foe the skill is pointed at: the player's
// selected enemy, or the player when an enemy acts. `allEnemies` is every living member
// of the foe side other than the user. `randomEnemy` is one of those, walking the pack
// in order. `lowestHpAlly` is the one of those with the lowest health percent; a tie
// keeps the earlier seat. From the acting foe those seats are allies, and the aim never
// selects the player, so the name is not `lowestHpEnemy`. `self` is the unit using the skill.
enum class EffectAim : u8 { Self, Target, AllEnemies, RandomEnemy, LowestHpAlly };

// When an effect runs. Battle dispatches these. It does not look at a skill id.
// always is folded into the unit (a flat stat, or a missing-health bonus on a blow).
// onUse runs when the skill is spent. onHit runs after that skill's damage lands.
// onBlock runs when a guard reduces a hit against the unit. onTurnStart runs when the
// unit's turn is actually taken. onDamaged runs when a hit lowers the unit's health.
enum class EffectTrigger : u8 { Always, OnUse, OnHit, OnBlock, OnTurnStart, OnDamaged };

// What an effect does. Which fields are set comes from the recipe. A tune cannot add a field
// the recipe left out, and it cannot change the op.
enum class EffectOp : u8 {
    Damage,
    Heal,
    Guard,
    Reflect,
    Empower,
    Harden,
    Stat,
    StatPerMissingHp,
    GrantFocus,
    GrantMana,
    ApplyStatus,
    StunIfWindingUp,
};

// One effect. An engaged optional is a field the recipe set, which a later tune may replace.
// An empty optional is not on this effect. Power on damage, heal, and reflect is what a rank
// adds to. A guard's Amount is a percent and is not ranked.
struct EffectDef {
    std::string Id;
    EffectTrigger Trigger = EffectTrigger::OnUse;
    EffectOp Op = EffectOp::Damage;
    std::optional<i32> Power;
    std::optional<i32> Amount;
    std::optional<i32> Percent;
    std::optional<i32> Per;
    std::optional<i32> Max;
    std::optional<i32> Turns;
    std::optional<i32> Every;
    std::optional<std::string> Stat;
    std::optional<std::string> Scaling;
    std::optional<std::string> Status;
    // Empty: use the skill's target. A skill target of "enemy" means EffectAim::Target.
    std::optional<EffectAim> Aim;
    // Damage only. When set, the blow lands on an aim only while that aim holds the status.
    // Checked when the effect resolves, before onHit. Consume spends that status at the end of
    // the use: every damage effect in the use still sees it, and the use does not apply it again.
    std::optional<std::string> IfTargetHas;
    bool Consume = false;
};

// A spell school from schools.json. A skill that names one is a spell of that school.
// Resource is the pool the skill's cost is paid from: "focus" or "mana". A physical skill
// has no school and spends focus. Adding a school is a row in that file. The fight does
// not branch on the school id, only on the resource that row names.
struct SchoolDef {
    std::string Id;
    std::string Name;
    std::string Resource;
};

// A catalog skill, after its own tune and before any grant tune. Effects keep the ids a tune
// targets. Name, target, focus cost, and windup stay here. School is empty on a physical
// skill. A spell sets it to a school id.
struct SkillDef {
    std::string Id;
    std::string Name;
    std::string Description;
    SkillKind Kind = SkillKind::Active;
    SkillTarget Target = SkillTarget::Enemy;
    std::string School;
    i32 FocusCost = 0;
    i32 Windup = 0; // active damage: telegraph turns before the hit. 0 hits now
    std::vector<EffectDef> Effects;
    // Labels a System deed can count, such as heal. Empty feeds no tag.
    std::vector<std::string> Tags;

    [[nodiscard]] const EffectDef* FindEffect(std::string_view id) const;
};

// One class, enemy, or item grant, resolved to its own copy at load time. Id is the catalog
// skill id, which is also the key skill ranks use. Resolved is the recipe, then the skill tune,
// then this grant's tune. Battle reads the copy. Tuned is set when the grant listed a tune.
struct SkillGrant {
    std::string Id;
    SkillDef Resolved;
    bool Tuned = false;
};

// A named condition from statuses.json. Zero fields are unused. Stacks up to MaxStacks, and
// TurnsLeft starts at Turns. DamagePerTurn is dealt at the start of the afflicted unit's turn,
// once per stack. DamageTakenPercent and DamageDealtPercent add (25 and 25 is 50). SkipAction
// spends the unit's action.
struct StatusDef {
    std::string Id;
    std::string Name;
    std::string Description;
    i32 DamagePerTurn = 0;
    i32 Turns = 1;
    i32 MaxStacks = 1;
    i32 DamageTakenPercent = 0;
    i32 DamageDealtPercent = 0;
    bool SkipAction = false;
    // Status ids this one blocks while it is up. An enraged boss can list "stunned".
    std::vector<std::string> Resists;
    // Labels such as curse. A kill counts as cursed only while a curse tag is still up.
    std::vector<std::string> Tags;
};

// The integers from combat.json. Damage, before a guard, is
//   max(MinDamage, power + scalingStat * AttackNumerator / AttackDenominator
//                      - defense * DefenseNumerator / DefenseDenominator)
// and an empower percent is applied to the attack term first. Heal uses the same attack term
// with no defense. Max health is stamina times HpPerStamina. Focus and mana maxes are
// floor(PoolK/1000 * primary + PoolM/1000 * intellect): focus uses stamina, mana uses will.
// PoolK 1000 and PoolM 250 are k = 1 and m = 0.25. Both pools rise by their per-turn amount
// at the start of the hero's turn, and by the wait amount when they wait. Denominators are
// at least 1.
struct CombatRules {
    i32 HpPerStamina = 1;
    i32 MinDamage = 0;
    i32 AttackNumerator = 1;
    i32 AttackDenominator = 1;
    i32 DefenseNumerator = 1;
    i32 DefenseDenominator = 1;
    // Thousandths. 1000 is 1. 250 is 0.25. Both pools share this pair.
    i32 PoolK = 1000;
    i32 PoolM = 250;
    i32 FocusPerTurn = 0;
    i32 FocusOnWait = 0;
    i32 ManaPerTurn = 0;
    i32 ManaOnWait = 0;
    // How many foes one fight seats. combat.json names it. A map contact seats this
    // many and leaves the rest queued. A summon stops at the same number. 3 in the
    // sample and in the shipped file.
    i32 MaxFoes = 3;
};

// What a level-up does to current HP. The new max is always the new stamina. Gained adds
// the increase in that max (a full hero stays full, a wound keeps its missing health plus
// nothing extra). Full refills. Kept leaves the wound, then clamps it to the new max.
// Focus is not part of this rule. progress.json names which one the run uses.
enum class LevelHpRule : u8 { Gained, Full, Kept };

[[nodiscard]] inline const char* ToString(LevelHpRule rule)
{
    if (rule == LevelHpRule::Full)
        return "full";
    if (rule == LevelHpRule::Kept)
        return "kept";
    return "gained";
}

// The integers from progress.json. XpToReach[n] is the total XP required to be level n+1, and
// the first entry is 0. Rank starts at 1 and stops at MaxSkillRank. UsesPerRank is either one
// integer (a flat step: rank = 1 + uses / step) or a longer strictly increasing list of the
// total uses required to reach rank 2, rank 3, and so on. Each rank above 1 adds PowerPerRank
// to that skill's power (damage, healing, and a reflect's flat power, not a guard's percent).
// LevelHp is the level-up rule above.
struct ProgressRules {
    std::vector<i32> XpToReach;
    std::vector<i32> UsesPerRank;
    i32 MaxSkillRank = 1;
    i32 PowerPerRank = 0;
    LevelHpRule LevelHp = LevelHpRule::Gained;
};

// 1 when the table is empty. XP below the first step stays at 1, and XP past the last step
// stays at the last level.
[[nodiscard]] inline i32 LevelForXp(const ProgressRules& rules, i32 xp)
{
    i32 level = 1;
    if (xp < 0)
        xp = 0;
    for (usize i = 1; i < rules.XpToReach.size(); ++i) {
        if (xp < rules.XpToReach[i])
            break;
        level = static_cast<i32>(i) + 1;
    }
    return level;
}

// Total XP required to reach `level + 1`. At max level this is the last step, which the hero
// has already passed.
[[nodiscard]] inline i32 NextLevelXp(const ProgressRules& rules, i32 level)
{
    if (rules.XpToReach.empty())
        return 0;
    if (level < 1)
        level = 1;
    if (static_cast<usize>(level) >= rules.XpToReach.size())
        return rules.XpToReach.back();
    return rules.XpToReach[static_cast<usize>(level)];
}

[[nodiscard]] inline bool AtMaxLevel(const ProgressRules& rules, i32 level)
{
    return rules.XpToReach.empty() || level >= static_cast<i32>(rules.XpToReach.size());
}

// Rank 1 at 0 uses, capped at MaxSkillRank. One UsesPerRank entry (or none) is a flat step.
// A longer list is the cumulative uses required for rank 2, then rank 3, and so on.
[[nodiscard]] inline i32 RankForUses(const ProgressRules& rules, i32 uses)
{
    if (uses < 0)
        uses = 0;
    i32 rank = 1;
    if (rules.UsesPerRank.size() <= 1) {
        i32 step = 1;
        if (!rules.UsesPerRank.empty() && rules.UsesPerRank[0] > 0)
            step = rules.UsesPerRank[0];
        rank = 1 + uses / step;
    } else {
        for (const i32 threshold : rules.UsesPerRank) {
            if (uses < threshold)
                break;
            ++rank;
        }
    }
    const i32 cap = rules.MaxSkillRank < 1 ? 1 : rules.MaxSkillRank;
    if (rank > cap)
        rank = cap;
    return rank;
}

// What a System deed counts. Kill, skill, and item deeds name an id or a tag (or both,
// and then both have to be on the event). Tag counts skill and item events that carried
// the tag, so a heal skill and a heal potion can feed one meld. Level stores the highest
// level the bus has seen, not a sum. Mark counts a playstyle fact (a guard that blocked,
// a flee, gold earned). Class is the hero's class id. Title is an owned title, or a worn
// one when Worn is set.
enum class DeedOn : u8 { Kill, Skill, Item, Tag, Level, Mark, Class, Title };

// A deed is one count, or a compound. All is every part. Any is one part. Not is the
// one part, flipped. A count with no parts is the leaf the older files already wrote.
enum class DeedOp : u8 { Count, All, Any, Not };

struct DeedDef {
    DeedOp Op = DeedOp::Count;
    DeedOn On = DeedOn::Kill;
    std::string Id;
    std::string Tag;
    i32 AtLeast = 1;
    // Title counts. Worn means the title is equipped. Otherwise it is owned.
    bool Worn = false;
    // When set, AtLeast is compared with the sum of Amount, not the event count.
    // Older files omit this and keep counting events.
    bool Sum = false;
    std::vector<DeedDef> Parts;
};

// Facts the fight can report. The tag each one writes lives in titles.json, under
// system.marks. Dealt is not a counter: Battle tags a blow heavy when it clears the
// heavy share of the target's max health.
inline constexpr std::string_view kHabitBlocked = "blocked";
inline constexpr std::string_view kHabitHealed = "healed";
inline constexpr std::string_view kHabitDealt = "dealt";
inline constexpr std::string_view kHabitStatus = "status";
inline constexpr std::string_view kHabitFled = "fled";
inline constexpr std::string_view kHabitUntouched = "untouched";
inline constexpr std::string_view kHabitClutch = "clutch";
inline constexpr std::string_view kHabitGold = "gold";
inline constexpr std::string_view kHabitStep = "step";
inline constexpr std::string_view kHabitRegion = "region";
inline constexpr std::string_view kHabitHeavy = "heavy";
inline constexpr std::string_view kHabitFinisher = "finisher";
inline constexpr std::string_view kHabitDefensiveWin = "defensive_win";
inline constexpr std::string_view kHabitAfflictedWin = "afflicted_win";
inline constexpr std::string_view kHabitAggressiveWin = "aggressive_win";
inline constexpr std::string_view kHabitHeavyCrush = "heavy_crush";
inline constexpr std::string_view kHabitMarkedKill = "marked_kill";
inline constexpr std::string_view kHabitCastLow = "cast_low";

// One observed habit. Kind is one of the ids above. Id is a skill, item, status, or
// map when the fact has one. Amount is the damage, the gold, or 1. Tags are the
// skill or item tags that were on the fact, copied so a deed can name them.
struct HabitNote {
    std::string Kind;
    std::string Id;
    i32 Amount = 0;
    std::vector<std::string> Tags;
};

// One System-gated skill. It belongs to the class that lists it, and to that class's
// parent chain, so a Fighter rule can still be offered after a path is taken. Id is the
// offer id. Skill is the catalog skill the System grants when the deed is met.
struct SystemSkillRule {
    std::string Id;
    std::string Skill;
    DeedDef Deed;
};

// One modifier a title grants while it is worn. StatFlat and StatPercent name a primary.
// DamageTag's Stat is the foe tag and Amount is the percent. Xp, gold, and drop percents
// leave Stat empty. Titles have no rarity and do not evolve. How many can be worn is the
// class rarity's titleSlots. A title lists one or more of these. Gear and statuses can
// hand the same struct to StackModifiers later.
enum class ModKind : u8 { StatFlat, StatPercent, DamageTag, XpPercent, GoldPercent, DropPercent };

struct Modifier {
    ModKind Kind = ModKind::StatFlat;
    std::string Stat;
    i32 Amount = 0;
};

// Extra damage the attacker deals when the defender carries Tag. The fight adds these
// percents the same way a status adds damage dealt.
struct TagDamage {
    std::string Tag;
    i32 Percent = 0;
};

// The sums of one list of modifiers. Percents are added together, not multiplied.
// Damage rows with the same tag are one row. Flat and Percent use the six primaries.
struct ModifierStack {
    StatBlock Flat;
    StatBlock Percent;
    std::vector<TagDamage> Damage;
    i32 XpPercent = 0;
    i32 GoldPercent = 0;
    i32 DropPercent = 0;
};

struct TitleDef {
    std::string Id;
    std::string Name;
    std::string Description;
    DeedDef Deed;
    std::vector<Modifier> Bonus;
};

// One row of titles.json "system.marks". Kind is a habit id. Tag is the counter tag
// a deed names. An empty Tag writes no extra tag of its own.
struct SystemMark {
    std::string Kind;
    std::string Tag;
};

// Words and tunables for the System, from titles.json's system object. A file that
// omits the object uses these defaults, so an older titles file still loads.
struct SystemRules {
    std::string TitleNotice = "[System] Title earned: {name}";
    std::string SkillNotice = "[System] Skill unlocked: {name}";
    std::string MeldNotice = "[System] Path opened: {name}";
    std::string ObservedHeader = "[System] Your actions have been observed.";
    std::string ObservedFooter = "Ascension available: {name}.";
    std::string ObservedMany = "Several paths have opened. The choice is yours alone.";
    std::string LogLabel = "SYSTEM";
    std::string LogEmpty = "The System has written nothing.";
    i32 LogKeep = 32;
    // A crush-tagged hit is heavy when the damage is at least heavyCrushPercent of
    // the target's max health. Any other hit is heavy at heavyPercent. Battle writes
    // the heavy tag. An older titles file may still name heavyAt; the loader ignores it.
    i32 HeavyCrushPercent = 35;
    i32 HeavyPercent = 70;
    i32 DefendPercent = 20;
    i32 DefendMin = 8;
    i32 AggressiveTurns = 6;
    i32 AggressiveHits = 2;
    i32 ClutchPercent = 25;
    std::vector<SystemMark> Marks;

    // The tag this habit writes. A kind the table does not name uses the kind itself.
    [[nodiscard]] std::string TagFor(std::string_view kind) const
    {
        for (const SystemMark& mark : Marks) {
            if (mark.Kind == kind)
                return mark.Tag;
        }
        return std::string(kind);
    }
};

// Words for the title sheet in titles.json. EquipAsk, UnequipAsk, EquippedNote, and
// UnequippedNote may contain {name}, which the sheet replaces with the title's name.
struct TitleLabels {
    std::string Equipped;
    std::string Owned;
    std::string Empty;
    std::string None;
    std::string Open;
    std::string Hint;
    std::string EquipAsk;
    std::string UnequipAsk;
    std::string EquippedNote;
    std::string UnequippedNote;
    std::string Worn;
    std::string Held;
};

// How an evolution is offered. Guaranteed is the direct track: it opens at EvolveLevel
// with no other deed, so a meld that goes poorly still leaves the normal path. Meld opens
// at that level only once its deed is met. A missing offer in the file is guaranteed.
enum class EvolutionOffer : u8 { Guaranteed, Meld };

// A class. A base class (EvolvesFrom empty) has level-1 Stats and per-level Growth. Stats is
// that class's attribute grant. An evolution names the base it comes from and the level it is
// offered at; Bonus is the attribute grant it adds, and Growth applies to levels after that.
// Skills and Passives are what this class itself grants. Starter is set on a base class the
// player may return to when a build is reset. The list is read from data, so another starter
// is a JSON flag, not a code change.
//
// One skill choice a class offers once the hero reaches Level. The hero keeps one option for
// the run. Each option is a grant like a class skill: a catalog id, or an id with a tune. An
// option whose id the class already grants is an upgrade; its copy merges into that skill,
// the best value wins per field, and the one rank is shared.
struct SkillPick {
    i32 Level = 0;
    std::vector<SkillGrant> Options;
};

struct ClassDef {
    std::string Id;
    std::string Name;
    std::string Description;
    StatBlock Stats;
    StatBlock Bonus;
    StatBlock Growth;
    std::vector<SkillGrant> Skills;
    std::vector<SkillGrant> Passives;
    std::vector<SkillPick> Picks; // in level order
    std::string EvolvesFrom;
    i32 EvolveLevel = 0;
    bool Starter = false;
    // Rarity id from rarities.json. Empty earns no free points. An evolution that leaves
    // this empty uses its parent's rarity for the steps it owns.
    std::string Rarity;
    EvolutionOffer Offer = EvolutionOffer::Guaranteed;
    DeedDef Meld;
    // Observation line shown when this path is offered. A meld uses this once its
    // deed is met. A guaranteed path uses Observed when Observe holds, otherwise
    // ObservedFallback. Empty means the path adds no observation line.
    std::string Observed;
    std::string ObservedFallback;
    DeedDef Observe;
    bool HasObserve = false;
    std::vector<SystemSkillRule> SystemSkills;

    [[nodiscard]] bool IsEvolution() const { return !EvolvesFrom.empty(); }
};

// What an enemy does when its summon cannot join (a copy is already standing, or the
// fight has no seat). Act spends the turn on the ordinary pattern. Fizzle spends it on
// the refusal.
enum class BlockedSummon : u8 { Act, Fizzle };

// What a matching ai rule does. Pattern is the repeating list. Skill is one of this
// enemy's own grants.
enum class AiAction : u8 { Pattern, Skill };

// One condition. An empty string, or an optional that is not set, is not tested. Every
// field that is set has to hold. A percent uses the phase comparison: hp * 100 against
// maxHp * percent. AllyHpAtMost uses that comparison on the other living foes together:
// their current health over their combined maximum. Dead foes are left out of both
// totals. The acting foe, with no other living ally, does not satisfy it.
// AllyCountAtMost and AllyCountAtLeast count those same other living foes. The acting
// foe is not one of them, and a dead foe is not either. 0 is a foe whose allies have
// all fallen.
struct AiCondition {
    std::optional<i32> SelfHpAtMost;
    std::optional<i32> SelfHpAtLeast;
    std::optional<i32> TargetHpAtMost;
    std::optional<i32> TargetHpAtLeast;
    std::optional<i32> AllyHpAtMost;
    std::optional<i32> AllyCountAtMost;
    std::optional<i32> AllyCountAtLeast;
    std::string SelfStatus;
    std::string SelfStatusAbsent;
    std::string TargetStatus;
    std::string TargetStatusAbsent;
    std::optional<i32> TargetGuardAtLeast;
    std::optional<i32> SelfHardenAtLeast;
    std::optional<i32> Phase;
    std::string Next;
};

// The first matching rule wins. A skill that is the pattern head consumes the step.
// Any other skill is an insert and leaves the step where it is.
struct AiRule {
    AiCondition If;
    AiAction Action = AiAction::Pattern;
    std::string Skill;
};

// One entry of an enemy's drops list. Item is an item id. Message, when set, is the
// victory log line. An empty Message uses "Found <item name>."
struct DropDef {
    std::string Item;
    std::string Message;
};

struct EnemyDef {
    std::string Id;
    std::string Name;
    std::string Description;
    i32 Level = 1;
    StatBlock Stats;
    std::vector<SkillGrant> Skills; // active grants; each is its own copy
    i32 Experience = 0;
    i32 Gold = 0;
    bool Boss = false;     // the roster has one boss, last in the sample
    bool Unique = false;   // at most one of this id in an encounter; other ids may set it too
    bool HasColor = false; // when set, the fight draws a square in Red/Green/Blue
    u8 Red = 0;
    u8 Green = 0;
    u8 Blue = 0;
    std::vector<std::string> Pattern; // repeating skill ids; empty picks the strongest hit
    std::vector<AiRule> Ai;           // ordered interrupts; empty leaves the pattern in charge
    i32 PhaseAtPercent = 0;           // 0 means one phase. Otherwise phase 2 begins at this health
    std::string PhaseStatus;          // applied once when phase 2 begins
    // In phase 2, every SummonEvery actions, this enemy calls SummonId into the fight.
    // Empty SummonId means no add. A second copy is not called while one is still standing.
    // A corpse does not count as standing and does not hold a seat. IfBlocked is what
    // happens on the turn that cannot place the add. Fizzle is the refusal; act is the
    // ordinary pattern action for that turn.
    std::string SummonId;
    i32 SummonEvery = 0;
    BlockedSummon IfBlocked = BlockedSummon::Fizzle;
    // Granted when this foe is in a victorious fight. Empty means no drop.
    // A rarity with UniquePerType is claimed once; other drops can land again.
    // Message on a drop, when set, replaces the generic "Found <item name>." line.
    std::vector<DropDef> Drops;
    // Labels a kill deed can count, such as goblin or humanoid. Empty matches no tag.
    std::vector<std::string> Tags;
};

// A fight. Enemies lists enemy ids, and the same id may appear more than once (a pack),
// except an enemy with Unique set, which can be listed once. Different unique enemies
// may share a fight. The list cannot be longer than CombatRules::MaxFoes. A map contact
// that gathers more foes than that seats MaxFoes and queues the rest; it does not grow
// this list.
// The sandbox walks this list. One id is still a normal single-enemy fight. Zone is the
// campaign stretch drawn above the foe name. Empty means that line is absent. The log
// never includes it.
struct EncounterDef {
    std::string Id;
    std::string Name;
    std::string Zone;
    std::vector<std::string> Enemies;
};

enum class GearSlot : u8 { Weapon, Offhand, Armor, Accessory, Consumable };

// One named rectangle in the icon sheet. x, y, width, and height are pixels of the sheet,
// origin at the top-left. The same rectangle is used for the accent sheet.
struct IconDef {
    std::string Id;
    i32 X = 0;
    i32 Y = 0;
    i32 Width = 0;
    i32 Height = 0;
};

// One row of rarities.json. Red, green, and blue are the #RRGGBB color: the accent layer is
// multiplied by it, and the item name is drawn in it. The display name is also appended on
// shop, bag, and worn rows. UniquePerType comes from the optional uniquePerType flag. A rarity
// with that flag may be used by at most one item of each slot. Slot is the item type: weapon,
// offhand, armor, accessory, or consumable. The item already names its own icon.
struct RarityDef {
    std::string Id;
    std::string Name;
    u8 Red = 0;
    u8 Green = 0;
    u8 Blue = 0;
    bool UniquePerType = false;
    // Free stat points a class of this rarity earns on each level step, on top of the
    // class growth. Items ignore it. 0 is the default, so a row that omits it changes nothing.
    i32 FreePoints = 0;
    // How many titles a class of this rarity can wear. A row that omits it wears none.
    // Items ignore it. Only an equipped title grants its bonus.
    i32 TitleSlots = 0;
};

struct ItemDef {
    std::string Id;
    std::string Name;
    std::string Description;
    std::string Icon;                 // id in the icon sheet
    std::string Rarity;               // id in rarities.json
    GearSlot Slot = GearSlot::Weapon; // item type for UniquePerType
    StatBlock Bonus;
    i32 Value = 0;          // gold to buy one
    bool TwoHanded = false; // weapons only; fills the offhand as well
    i32 Heal = 0;           // consumable: flat health, not the skill formula
    i32 Focus = 0;          // consumable: flat focus, capped at the fighter's pool
    // Resolved grants from the optional "grants" list. Empty on the shipped gear. A worn
    // piece's grants join the class skills. A consumable cannot grant, and an item grants
    // at most one active skill (passives are not capped).
    std::vector<SkillGrant> Grants;
    // Foe ids from enemies.json. The shop withholds the item until every one of them has
    // been defeated. Empty means the item is always offered. The ids live in the item file.
    std::vector<std::string> RequiresDefeated;
    // Labels an item-use deed can count. A heal potion can share a tag with a heal skill.
    std::vector<std::string> Tags;
};

// The shop, and the bag it sells into. BagSlots is how many stacks the hero can
// carry. StackSize is the most of one item a single stack holds. Selling pays
// value * SellNumerator / SellDenominator, rounded down.
struct ShopDef {
    std::string Id;
    std::string Name;
    std::string Keeper;
    // Dialogue id, a file under data/dialogue/. Empty means the shop opens straight away.
    std::string Dialogue;
    i32 BagSlots = 0;
    i32 StackSize = 1;
    i32 SellNumerator = 1;
    i32 SellDenominator = 1;
    std::vector<std::string> Stock;
};

// A flag expression. Negate flips the result. Tail empty means Head is a flag set by
// a node or a choice. Tail set means Head is a named id list and Tail is a member:
// found.alphas_fang is true while that id is in the list named found. The lists are
// supplied by the run. This struct does not know which list is drops or foes.
struct FlagExpr {
    bool Negate = false;
    std::string Head;
    std::string Tail;
};

// Where a choice goes. Next is another node in the same file. End closes the talk.
// Action is a verb id the game already knows how to perform, such as shop_open.
enum class TalkChoiceKind : u8 { Next, End, Action };

struct DialogueChoice {
    std::string Text;
    TalkChoiceKind Kind = TalkChoiceKind::Next;
    std::string Next;
    std::string Action;
    std::vector<FlagExpr> Requires;
    std::vector<std::string> Sets;
};

// One line of a talk. Note is tone for the writer and is not drawn. Line may contain
// '/' to break the box; the slash is not drawn. Requires gates this node. The first
// node in the file whose requirements hold is where the talk starts. Sets is applied
// when the node is entered.
struct DialogueNode {
    std::string Id;
    std::string Line;
    std::string Note;
    std::vector<FlagExpr> Requires;
    std::vector<std::string> Sets;
    std::vector<DialogueChoice> Choices;
};

// How one titleSense line decides it is the remark. Equipped and Owned name a catalog
// title. Heard names a title whose rumor flag is already set. AnyEquipped is whatever
// title is worn in the earliest slot. Fallback is the else, and the file puts it last.
// A worn title is noticed only when the NPC opts in. Owned still matches a title that
// is not being worn, and that check stays rare. Heard matches after the title comes off.
enum class TitleSenseWhen : u8 { Equipped, Owned, AnyEquipped, Fallback, Deed, Heard };

struct TitleSenseLine {
    TitleSenseWhen When = TitleSenseWhen::Fallback;
    std::string TitleId;
    std::string Line;
    // Set when When is Deed. The same deed a title or a meld can name.
    DeedDef WhenDeed;
};

struct TitleSense {
    std::vector<TitleSenseLine> Lines;
};

// One NPC file under data/dialogue/. Id matches the file name. Name is the label
// the dialogue box draws for this speaker. Portrait is the art-pack id drawn
// beside that label. Empty means the box draws no portrait. Sense, when it has
// lines, is the remark this NPC makes about a title. It does not pick the start node.
// SeesTitles is the opt-in for a worn title. HearsAfterSeconds is how long the hero
// must have spent on the hub before this NPC's rumor flags are written. Negative
// means the key was omitted, and this NPC never gains those flags.
struct DialogueDef {
    std::string Id;
    std::string Name;
    std::string Portrait;
    bool SeesTitles = false;
    f32 HearsAfterSeconds = -1.0f;
    TitleSense Sense;
    std::vector<DialogueNode> Nodes;

    [[nodiscard]] bool HearsRumors() const { return !SeesTitles && HearsAfterSeconds >= 0.0f; }

    [[nodiscard]] const DialogueNode* FindNode(std::string_view id) const;
};

// True when every foe in RequiresDefeated is in `defeated`. An item with an empty list is
// offered. The shop and the buy path both use this, so a locked row cannot be purchased.
[[nodiscard]] inline bool ItemIsOffered(const ItemDef& item, std::span<const std::string> defeated)
{
    for (const std::string& foe : item.RequiresDefeated) {
        bool down = false;
        for (const std::string& id : defeated) {
            if (id == foe)
                down = true;
        }
        if (!down)
            return false;
    }
    return true;
}

[[nodiscard]] inline i32 SellPrice(const ShopDef& shop, i32 value)
{
    if (value <= 0 || shop.SellNumerator <= 0 || shop.SellDenominator <= 0)
        return 0;
    const i64 price = static_cast<i64>(value) * shop.SellNumerator / shop.SellDenominator;
    if (price > 999999)
        return 999999;
    return static_cast<i32>(price);
}

[[nodiscard]] const char* ToString(SkillKind kind);
[[nodiscard]] const char* ToString(SkillTarget target);
[[nodiscard]] const char* ToString(EffectAim aim);
[[nodiscard]] const char* ToString(EffectTrigger trigger);
[[nodiscard]] const char* ToString(EffectOp op);
[[nodiscard]] const char* ToString(GearSlot slot);

// floor(k * primary + m * secondary), with k and m in thousandths (1000 = 1, 250 = 0.25).
// A negative stat counts as zero. The result is clamped to 0..999999.
[[nodiscard]] inline i32 PoolMax(i32 primary, i32 secondary, i32 kThousandths, i32 mThousandths)
{
    if (primary < 0)
        primary = 0;
    if (secondary < 0)
        secondary = 0;
    if (kThousandths < 0)
        kThousandths = 0;
    if (mThousandths < 0)
        mThousandths = 0;
    const i64 sum = static_cast<i64>(kThousandths) * primary +
                    static_cast<i64>(mThousandths) * secondary;
    i64 max = sum / 1000;
    if (max > 999999)
        max = 999999;
    return static_cast<i32>(max);
}

[[nodiscard]] inline i32 FocusMaxOf(const StatBlock& stats, const CombatRules& rules)
{
    return PoolMax(stats.Stamina, stats.Intellect, rules.PoolK, rules.PoolM);
}

[[nodiscard]] inline i32 ManaMaxOf(const StatBlock& stats, const CombatRules& rules)
{
    return PoolMax(stats.Will, stats.Intellect, rules.PoolK, rules.PoolM);
}

// --- StatBlock (inline: six fields, no reason to hide them in a .cpp) ---

inline const i32* FindStatValue(const StatBlock& block, std::string_view id)
{
    if (id == "strength")
        return &block.Strength;
    if (id == "intellect")
        return &block.Intellect;
    if (id == "stamina")
        return &block.Stamina;
    if (id == "defense")
        return &block.Defense;
    if (id == "agility")
        return &block.Agility;
    if (id == "will")
        return &block.Will;
    return nullptr;
}

inline i32* FindStatValue(StatBlock& block, std::string_view id)
{
    return const_cast<i32*>(FindStatValue(static_cast<const StatBlock&>(block), id));
}

[[nodiscard]] inline i32 StatTotal(const StatBlock& block)
{
    return block.Strength + block.Intellect + block.Stamina + block.Defense + block.Agility +
           block.Will;
}

inline i32 StatBlock::Get(std::string_view id) const
{
    const i32* value = FindStatValue(*this, id);
    return value != nullptr ? *value : 0;
}

inline bool StatBlock::Set(std::string_view id, i32 value)
{
    i32* slot = FindStatValue(*this, id);
    if (slot == nullptr)
        return false;
    *slot = value;
    return true;
}

inline StatBlock& StatBlock::operator+=(const StatBlock& other)
{
    Strength += other.Strength;
    Intellect += other.Intellect;
    Stamina += other.Stamina;
    Defense += other.Defense;
    Agility += other.Agility;
    Will += other.Will;
    return *this;
}

inline StatBlock operator+(StatBlock left, const StatBlock& right)
{
    left += right;
    return left;
}

inline const char* ToString(SkillKind kind)
{
    return kind == SkillKind::Passive ? "passive" : "active";
}

inline const char* ToString(SkillTarget target)
{
    if (target == SkillTarget::Self)
        return "self";
    if (target == SkillTarget::AllEnemies)
        return "allEnemies";
    return "enemy";
}

inline const char* ToString(EffectAim aim)
{
    if (aim == EffectAim::Self)
        return "self";
    if (aim == EffectAim::AllEnemies)
        return "allEnemies";
    if (aim == EffectAim::RandomEnemy)
        return "randomEnemy";
    if (aim == EffectAim::LowestHpAlly)
        return "lowestHpAlly";
    return "target";
}

inline const char* ToString(EffectTrigger trigger)
{
    if (trigger == EffectTrigger::Always)
        return "always";
    if (trigger == EffectTrigger::OnUse)
        return "onUse";
    if (trigger == EffectTrigger::OnHit)
        return "onHit";
    if (trigger == EffectTrigger::OnBlock)
        return "onBlock";
    if (trigger == EffectTrigger::OnTurnStart)
        return "onTurnStart";
    return "onDamaged";
}

inline const char* ToString(EffectOp op)
{
    if (op == EffectOp::Heal)
        return "heal";
    if (op == EffectOp::Guard)
        return "guard";
    if (op == EffectOp::Reflect)
        return "reflect";
    if (op == EffectOp::Empower)
        return "empower";
    if (op == EffectOp::Harden)
        return "harden";
    if (op == EffectOp::Stat)
        return "stat";
    if (op == EffectOp::StatPerMissingHp)
        return "statPerMissingHp";
    if (op == EffectOp::GrantFocus)
        return "grantFocus";
    if (op == EffectOp::GrantMana)
        return "grantMana";
    if (op == EffectOp::ApplyStatus)
        return "applyStatus";
    if (op == EffectOp::StunIfWindingUp)
        return "stunIfWindingUp";
    return "damage";
}

inline const EffectDef* SkillDef::FindEffect(std::string_view id) const
{
    for (const EffectDef& effect : Effects) {
        if (effect.Id == id)
            return &effect;
    }
    return nullptr;
}

inline const DialogueNode* DialogueDef::FindNode(std::string_view id) const
{
    for (const DialogueNode& node : Nodes) {
        if (node.Id == id)
            return &node;
    }
    return nullptr;
}

inline const char* ToString(GearSlot slot)
{
    if (slot == GearSlot::Offhand)
        return "offhand";
    if (slot == GearSlot::Armor)
        return "armor";
    if (slot == GearSlot::Accessory)
        return "accessory";
    if (slot == GearSlot::Consumable)
        return "consumable";
    return "weapon";
}

} // namespace Ascension
