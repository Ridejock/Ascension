#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Ascension/Input/Controls.h"

#include "Ascension/Combat/Battle.h"
#include "Ascension/Map/Handoff.h"
#include "Ascension/Progress/Hero.h"
#include "Ascension/Progress/Inventory.h"

namespace Ascension {

// Where a saved run was. None is a run that had not started a fight. Ongoing is mid-fight.
// A snapshot in Fight restores that blow, including the foe and whose turn it is. An ongoing
// file with no snapshot starts the encounter over. Victory and defeat stay between fights
// so the same win is not awarded twice.
enum class RunStanding : u8 { None, Ongoing, Victory, Defeat };

// One run: the career, the bag, where the hero is standing, and the spawns already
// cleared. This is the current data version. Older files are migrated before they fill this.
struct RunState {
    CareerRecord Career;
    BagRecord Bag;
    std::vector<std::string> Defeated;
    // Drop item ids already claimed. A version 3 file with no list has claimed nothing.
    std::vector<std::string> Found;
    // Flags set by dialogue. A version 3 file with no list has set none.
    std::vector<std::string> Flags;
    // Empty when the run has no map yet. The tile is the hero's cell on that map.
    std::string MapId;
    MapTile Tile;
    // Spawn ids, stable across inserts and reorders. An id the data no longer has
    // stays here so a later file that brings the spawn back is still cleared.
    std::vector<std::string> Cleared;
    // Wounds a flee left, keyed by spawn id. The same shape the map keeps in memory.
    std::vector<FledWounds> Wounds;
    // The spawn an ongoing fight came from. Empty for a list fight, and between fights,
    // except a map win that is still choosing a path, spending class points, or picking
    // a skill. That file keeps this id and leaves it out of Cleared. A load opens the
    // choice instead of the map. The spawn is cleared once the choice is answered.
    std::string SpawnId;
    // Encounter id for the fight screen. Not an index: inserting a row does not shift it.
    std::string EncounterId;
    // Set by the version 3 migration until AdoptLegacyMap has read the maps. -1 after that,
    // and on a file that was written as version 4.
    i32 LegacyIndex = -1;
    std::string DirectEnemy;
    RunStanding Standing = RunStanding::None;
    bool ResourcesKnown = false;
    // False when an older file stored HP and focus and had no mana key. The load fills
    // mana to the hero's max instead of starting them at zero.
    bool ManaKnown = false;
    i32 Hp = 0;
    i32 Focus = 0;
    i32 Mana = 0;
    FightSnapshot Fight;
    // Off-road meter. A version 7 file that omits these keys starts at 0, on
    // the road, with the default roll. They are not a new save version.
    // Equipped titles are the same version. A file that omits titleEquip.count
    // wears its owned titles in order, up to the class rarity's slots. A file
    // that stores the count, including zero, keeps that list. Career.EquippedLegacy
    // is that missing-key mark. It is not written back.
    i32 DangerValue = 0;
    i32 DangerGrace = 0;
    bool DangerRoad = true;
    i32 DangerRng = 1;
    // An unresolved wild fight. The encounter id is EncounterId. The return
    // tile is where a flee steps back. A file without the key has none.
    bool Wild = false;
    MapTile WildReturn;
    // Seconds spent on the hub map. Leaving the hub does not clear it. A file
    // that omits townMs loads 0. It is not a new save version.
    f32 TownSeconds = 0.0f;
};

// Records the fight's result and the pools the caller wants kept. A win, a flee, and an
// ongoing blow store HP, focus, and mana. A loss stores whatever the caller passes, which
// is the refilled pools when the map has already sent the hero home. A flee is between
// fights (standing None) and still keeps the wound.
inline void RememberOutcome(RunState& run, BattleResult result, i32 hp, i32 focus, i32 mana)
{
    run.ResourcesKnown = true;
    run.ManaKnown = true;
    run.Hp = hp;
    run.Focus = focus;
    run.Mana = mana;
    if (result == BattleResult::Victory) {
        run.Standing = RunStanding::Victory;
        return;
    }
    if (result == BattleResult::Defeat) {
        run.Standing = RunStanding::Defeat;
        return;
    }
    if (result == BattleResult::Fled) {
        run.Standing = RunStanding::None;
        return;
    }
    run.Standing = RunStanding::Ongoing;
}

// True when a loaded run should open on the saved pools instead of full health.
[[nodiscard]] inline bool ResumeWound(const RunState& run)
{
    return run.ResourcesKnown;
}

// What WriteSave knows about the fight on screen. AwardVictory writes while the battle
// is still a victory and, when a choice is open, before the spawn is cleared.
// ChoiceOpen is Hero::NextFightBlock() being set: a path, class points, or a skill pick.
struct FightRecord {
    bool BattleLive = false;
    BattleResult Result = BattleResult::Fled;
    bool VitalsKnown = false;
    i32 Hp = 0;
    i32 Focus = 0;
    i32 Mana = 0;
    // Used when no battle is on screen. An ongoing file with a snapshot restores that blow.
    RunStanding Standing = RunStanding::None;
    bool ResumeKnown = false;
    FightSnapshot Resume;
    std::string ResumeSpawn;
    // ExportFight() while the battle is still going. Ignored once the fight is over.
    FightSnapshot Live;
    // A map fight that has not been settled. SpawnId is that spawn.
    bool SpawnActive = false;
    std::string SpawnId;
    bool ChoiceOpen = false;
};

// Standing, pools, the fight snapshot, and the spawn id. A victory with ChoiceOpen keeps
// the spawn id and does not store a snapshot: the blow is over, and the career is the
// choice. An ongoing fight is unchanged. A finished fight with no choice leaves the spawn
// id empty, which is a list fight and a map win that has already settled.
inline void RecordFight(RunState& run, const FightRecord& in)
{
    if (in.BattleLive && in.Result == BattleResult::Ongoing) {
        RememberOutcome(run, BattleResult::Ongoing, in.Hp, in.Focus, in.Mana);
        run.Fight = in.Live;
        if (in.SpawnActive)
            run.SpawnId = in.SpawnId;
        return;
    }
    if (in.VitalsKnown) {
        BattleResult result = BattleResult::Fled;
        if (in.BattleLive)
            result = in.Result;
        else if (in.Standing == RunStanding::Victory)
            result = BattleResult::Victory;
        else if (in.Standing == RunStanding::Defeat)
            result = BattleResult::Defeat;
        else if (in.Standing == RunStanding::Ongoing)
            result = BattleResult::Ongoing;
        RememberOutcome(run, result, in.Hp, in.Focus, in.Mana);
        if (result == BattleResult::Ongoing && in.ResumeKnown) {
            run.Fight = in.Resume;
            run.SpawnId = in.ResumeSpawn;
        }
    } else {
        run.Standing = in.Standing;
    }
    if (run.Standing != RunStanding::Victory || run.Fight.Known)
        return;
    if (!in.SpawnActive || !in.ChoiceOpen || in.SpawnId.empty())
        return;
    run.SpawnId = in.SpawnId;
}

// What a loaded spawn id should do. Walk is the map. Resume is an ongoing blow.
// Hold is a map win whose choice is still open: the fight screen stays up and the
// map does not take keys. Settle is that win after the choice was already answered
// and the spawn still has to be cleared. The spawn is cleared then.
enum class LoadedSpawn : u8 { Walk, Resume, Hold, Settle };

[[nodiscard]] inline LoadedSpawn PlanLoadedSpawn(RunStanding standing, std::string_view spawnId,
                                                 bool fightKnown, const char* block)
{
    if (!spawnId.empty() && (fightKnown || standing == RunStanding::Ongoing))
        return LoadedSpawn::Resume;
    if (!spawnId.empty() && standing == RunStanding::Victory) {
        if (block != nullptr && block[0] != '\0')
            return LoadedSpawn::Hold;
        return LoadedSpawn::Settle;
    }
    return LoadedSpawn::Walk;
}

// Where a key goes once pause and the front are out of the way. Overland is the map,
// and it never answers a choice. Choice is HandleChoice: Confirm and the number keys
// pick the open path, class point, or skill. Battle is a fight that is still going.
// A loaded Hold keeps the spawn fight up, so this returns Choice and not Overland.
enum class PlayKey : u8 { Overland, Choice, Battle };

[[nodiscard]] inline PlayKey RoutePlayKey(bool onMap, bool spawnFightOpen, bool battleLive,
                                          BattleResult result)
{
    if (onMap && !spawnFightOpen)
        return PlayKey::Overland;
    if (!battleLive || result != BattleResult::Ongoing)
        return PlayKey::Choice;
    return PlayKey::Battle;
}

enum class RunSaveError : u8 {
    None,
    NotFound,
    Corrupt,
    TooNew,
    NoMigration,
    WriteFailed,
    BadData,
};

struct RunLoad {
    RunState Run;
    u32 FileVersion = 0;
    RunSaveError Error = RunSaveError::None;
    std::string Message;
    bool FromBackup = false;

    explicit operator bool() const { return Error == RunSaveError::None; }
};

// The file written before numbered slots existed. It stays in the folder under this name.
// A new game does not rename it and does not write over it unless the player loaded it.
inline constexpr std::string_view kLegacySaveSlot = "run";

// slot-1, slot-2, ... Emerald slot names are letters, digits, '_' and '-'.
[[nodiscard]] inline std::string NumberedSaveSlot(i32 number)
{
    return "slot-" + std::to_string(number);
}

// One file in the save folder. Numbered slots are always listed, empty or not. The legacy
// file is listed after them only when it is present, so an old run.sav is a slot beside
// the numbered ones and is not moved.
struct SaveSlot {
    std::string Id;
    i32 Number = 0;
    bool Legacy = false;
    bool Occupied = false;
    bool Readable = false;
    bool FromBackup = false;
    // Unix seconds from the save header. 0 when the file is missing or unreadable.
    i64 SavedAt = 0;
    std::string Name;
    std::string ClassId;
    i32 Xp = 0;
};

// Index of the readable slot with the greatest SavedAt. A tie keeps the earlier slot.
// -1 when none can be loaded. Continue uses this. The legacy file wins only when it
// was written later than every numbered slot.
[[nodiscard]] inline i32 NewestSaveSlot(const std::vector<SaveSlot>& slots)
{
    i32 best = -1;
    for (i32 index = 0; index < static_cast<i32>(slots.size()); ++index) {
        if (!slots[static_cast<usize>(index)].Readable)
            continue;
        if (best < 0 || slots[static_cast<usize>(index)].SavedAt >
                            slots[static_cast<usize>(best)].SavedAt)
            best = index;
    }
    return best;
}

// Numbered slots plus the legacy file, written with Emerald's versioned text save. The
// current data version is kVersion. A file from the previous version is migrated one step
// at a time when it is read. The write goes to a temp file and is renamed over that slot,
// and a damaged file falls back to the previous good copy. The folder is the per-user path
// unless a test passes its own. Write and Read with no slot name use the legacy file, so
// a script that already writes run.sav still does.
class RunSave {
public:
    // Version 9. Grandfathered meld ids (grandfather.count, grandfather.N) keep a
    // pre-0.1.9 offer that the old heal, crush, or hexed rule had already opened,
    // and only while the hero is still a base class. The migration does not invent
    // the new counters. fight.prevented, fight.heavy, fight.victoryNoted, and the
    // pending habit list keep a mid-fight save's playstyle totals. A file that
    // omits them loads zero, false, and an empty list.
    // Version 8. The System log (notice.count, notice.N) and the meld ids already
    // announced (meldNoted.count, meldNoted.N) are stored. A version 7 file has
    // neither. The migration sets system.settled so the first evaluation records
    // melds that are already open and does not announce them. fight.hurt is the
    // damage a saved fight has already dealt the hero. A file that stores it,
    // including zero, keeps that number. A known fight that omits the key is
    // loaded as already hurt, so the win cannot count as untouched. townMs is
    // optional on this same version: milliseconds spent on the hub. Omitting it
    // loads 0. Leaving the hub does not clear the stored count.
    // Version 7. The System ledger (counters, titles, skill offers, granted skills, and
    // spent free points) is stored, plus free.floor. A version 6 file has none of those
    // keys. The migration marks it free.legacy so the load settles free points at the
    // level already reached, instead of asking for every past level at once. Equipped
    // titles (titleEquip.count and titleEquip.N) are optional on this same version. A
    // file that omits them wears the owned titles in order, up to the class rarity's
    // slots, so a run that accepted a title before slots existed keeps that bonus when
    // a slot is open. A file that stores the count, including zero, keeps that list.
    // The off-road meter (danger, danger.grace, danger.road, danger.rng) and a wild
    // fight (wild, wild.x, wild.y) are optional too. A file that omits them loads
    // with an empty meter. Paused is danger above 0 while danger.road is set. It is
    // not its own key. Version 6 is the six primaries, and the carried pools are HP,
    // focus, and mana. A version 5
    // file keeps its class and name. A custom build's vitality becomes stamina and its
    // focus attribute becomes will; intellect is 0 until spent. A missing mana key is
    // filled to the new max on load, not stored as zero. Version 5 is the named hero.
    // Version 4 is a map id and a tile, cleared spawns are string ids, and HP and focus
    // are kept between fights, including after a flee. Found ids and dialogue flags were
    // already optional in version 3: a missing list claimed nothing and set no talk flags.
    static constexpr u32 kVersion = 9;

    explicit RunSave(std::filesystem::path folder);

    // Paths::GetPrefPath("Ridejock", "Ascension") / "saves", or "saves" when that path
    // cannot be created.
    [[nodiscard]] static std::filesystem::path DefaultFolder();

    [[nodiscard]] const std::filesystem::path& Folder() const { return m_Folder; }

    // `slot` is a numbered id or kLegacySaveSlot. An unknown name fails the write.
    bool Write(const RunState& run, std::string& error,
               std::string_view slot = kLegacySaveSlot) const;
    [[nodiscard]] RunLoad Read(std::string_view slot = kLegacySaveSlot) const;
    // `numberedCount` is saveSlotCount. It is clamped to kMinSaveSlots..kMaxSaveSlots.
    // Empty numbered slots are included. The legacy file is appended only when it exists.
    [[nodiscard]] std::vector<SaveSlot> List(i32 numberedCount) const;

private:
    std::filesystem::path m_Folder;
};

// Version 3 stored `position` as an index into encounters.json, and defeated foe ids.
// The registered step renames that index to `legacy.index` and drops `position`, so a
// list index is never read as a tile. It also drops HP on a victory or a defeat: version
// 3 did not carry pools after a finished fight, and a version 1 file can still hold the
// old health field. An ongoing file keeps its HP and its fight snapshot. The snapshot
// has no spawn id, because those fights were the list.
//
// This applies `legacy.index` once the maps are loaded, then clears it. A version 4 run
// has no legacy index, and this does nothing.
//
// * The encounter id is the encounter at that index, or the first encounter when the
//   index is past the end. The fight screen resumes that id. The index is not written
//   again.
// * The hero stands on the start tile of the map with `hub` set. When no map sets it,
//   the first map in file order is the stand-in. No maps leaves the place empty.
// * A spawn is cleared when its encounter id is one of the defeated ids. The list stores
//   foe ids, and a one-foe encounter uses that same id, so those spawns match. An
//   encounter id that is not a foe id (the wolf pack) is not cleared. A spawn with
//   `once` left false stays up: list progress does not remove a repeatable seat.
//   The ids are copied from the data loaded now. A spawn added after this run is saved
//   as version 4 is not cleared by the old index.
// * `found` is left alone, so a claimed drop such as Alpha's Fang stays claimed.
void AdoptLegacyMap(const Database& data, RunState& run);

} // namespace Ascension
