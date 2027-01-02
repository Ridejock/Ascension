// The System bus: deed counters, title thresholds, class-rarity free points, the guaranteed
// track beside the heal and crush melds, and a ledger that recovers a new deed on load.
// No window or GPU.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "Ascension/Combat/Battle.h"
#include "Ascension/Progress/Hero.h"
#include "Ascension/Progress/RunSave.h"
#include "Ascension/Progress/TitleSheet.h"
#include "Check.h"
#include "Emerald/Save/Save.h"

namespace {

using namespace Ascension;

namespace fs = std::filesystem;

const fs::path kSample = ASCENSION_DATA_DIR;

struct TempDir {
    fs::path Path;

    explicit TempDir(const char* name)
    {
        Path = fs::temp_directory_path() / name;
        std::error_code error;
        fs::remove_all(Path, error);
        fs::create_directories(Path);
    }

    ~TempDir()
    {
        std::error_code error;
        fs::remove_all(Path, error);
    }
};

Database LoadDir(const fs::path& dir, const char* what)
{
    Database data(dir);
    DataError error;
    Check(data.Load(&error), what);
    if (!error.Message.empty())
        std::printf("    %s\n", error.Message.c_str());
    return data;
}

Database Sample()
{
    return LoadDir(kSample, "sample data loads");
}

Database Shipped()
{
    return LoadDir(ASCENSION_SHIPPED_DATA_DIR, "shipped data loads");
}

bool SkillTagged(const Database& data, std::string_view skillId, std::string_view tag)
{
    const SkillDef* skill = data.FindSkill(skillId);
    if (skill == nullptr)
        return false;
    for (const std::string& have : skill->Tags) {
        if (have == tag)
            return true;
    }
    return false;
}

Hero StartHero(const Database& data)
{
    Hero hero;
    std::string why;
    Check(hero.Start(data, why), "a hero starts");
    if (!why.empty())
        std::printf("    %s\n", why.c_str());
    return hero;
}

bool HasId(const std::vector<std::string>& ids, std::string_view id);
bool NoticeNames(const std::vector<std::string>& lines, std::string_view name);

void TestBusDispatch()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    SystemState state;
    SystemEvent goblins;
    goblins.Kind = SystemEventKind::Kill;
    goblins.Id = "goblin";
    goblins.Tags = {"goblin"};
    goblins.Amount = 99;
    DispatchSystem(state, data, "fighter", 1, goblins);
    Check(SystemCount(state, SystemEventKind::Kill, "goblin", "") == 99, "a kill id counts");
    Check(SystemCount(state, SystemEventKind::Kill, "", "goblin") == 99, "a kill tag counts");
    Check(SystemTagCount(state, "goblin") == 0, "a kill tag does not feed the shared tag");
    Check(state.TitleOffers.empty(), "99 goblins are short of the title");

    SystemEvent heal;
    heal.Kind = SystemEventKind::SkillUse;
    heal.Id = "second_wind";
    heal.Tags = {"heal"};
    heal.Amount = 2;
    DispatchSystem(state, data, "fighter", 1, heal);
    Check(SystemCount(state, SystemEventKind::SkillUse, "second_wind", "") == 2,
          "a skill use counts on its id");
    Check(SystemTagCount(state, "heal") == 2, "a skill tag feeds the shared tag");
    Check(SystemCount(state, SystemEventKind::Kill, "goblin", "") == 99,
          "a skill use does not move the kill count");

    SystemEvent draught;
    draught.Kind = SystemEventKind::ItemUse;
    draught.Id = "minor_potion";
    draught.Tags = {"heal"};
    DispatchSystem(state, data, "fighter", 1, draught);
    Check(SystemTagCount(state, "heal") == 3, "an item with the tag adds to the same total");
    Check(SystemCount(state, SystemEventKind::ItemUse, "minor_potion", "") == 1,
          "the item id has its own count");

    SystemEvent level;
    level.Kind = SystemEventKind::LevelUp;
    level.Amount = 4;
    DispatchSystem(state, data, "fighter", 4, level);
    level.Amount = 2;
    DispatchSystem(state, data, "fighter", 2, level);
    Check(SystemCount(state, SystemEventKind::LevelUp, "", "") == 4,
          "a level event keeps the highest level, it does not add");
}

void TestTitleThreshold()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    SystemState state;
    SystemEvent goblins;
    goblins.Kind = SystemEventKind::Kill;
    goblins.Id = "goblin";
    goblins.Tags = {"goblin"};
    goblins.Amount = 99;
    DispatchSystem(state, data, "fighter", 1, goblins);
    Check(state.TitleOffers.empty(), "the goblin title stays closed at 99");
    goblins.Amount = 1;
    DispatchSystem(state, data, "fighter", 1, goblins);
    Check(state.TitleOffers.size() == 1 && state.TitleOffers[0] == "goblin_slayer",
          "the hundredth goblin offers Goblin Slayer");
    DispatchSystem(state, data, "fighter", 1, goblins);
    Check(state.TitleOffers.size() == 1, "the offer is not listed twice");

    std::string why;
    Check(AcceptTitle(state, data, "goblin_slayer", why) && state.Titles.size() == 1 &&
              state.TitleOffers.empty() && state.Equipped.empty(),
          "accepting the title takes the offer and does not wear it");
    Check(TitleTagDamage(data, state).empty(), "an owned title does not change damage");
    state.Equipped.push_back("goblin_slayer");
    const std::vector<TagDamage> damage = TitleTagDamage(data, state);
    Check(damage.size() == 1 && damage[0].Tag == "humanoid" && damage[0].Percent == 10,
          "an equipped Goblin Slayer is 10 percent against humanoids");
    Check(!AcceptTitle(state, data, "goblin_slayer", why), "the title is not offered again");

    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    const i32 before = hero.Attributes().Strength;
    hero.NoteKill("wolf");
    Check(hero.TitlePending() && hero.TitleOffers().size() == 1 &&
              hero.TitleOffers()[0] == "wolf_cull",
          "one wolf kill offers Wolf Cull");
    Check(hero.AcceptTitle("wolf_cull", why), "Wolf Cull can be accepted");
    Check(hero.Attributes().Strength == before && !hero.TitleEquipped("wolf_cull"),
          "owning Wolf Cull does not add strength");
    Check(!hero.EquipTitle("wolf_cull", why), "a class with no rarity has no title slot");
    Check(hero.QueryTitles().size() == data.GetTitles().size(),
          "the query lists every catalog title");
    TitleFact wolf;
    Check(hero.TitleFactFor("wolf_cull", wolf) && wolf.Owned && !wolf.Equipped && wolf.Slot < 0 &&
              wolf.Name == "Wolf Cull" && !wolf.Bonus.empty() &&
              wolf.Bonus[0].Kind == ModKind::StatFlat && wolf.Bonus[0].Stat == "strength" &&
              wolf.Bonus[0].Amount == 1 &&
              !wolf.Description.empty(),
          "the query names an owned title and its bonus");
    Check(!hero.TitleFactFor("no_such_title", wolf), "an unknown title is not a fact");
}

void TestFreePoints()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    Check(RarityFreePoints(data, "common") == 1 && RarityFreePoints(data, "uncommon") == 2 &&
              RarityFreePoints(data, "rare") == 3 && RarityFreePoints(data, "") == 0 &&
              RarityFreePoints(data, "missing") == 0,
          "free points are the rarity row, and a missing rarity is zero");
    const RarityDef* commonRarity = data.FindRarity("common");
    const RarityDef* uncommonRarity = data.FindRarity("uncommon");
    const RarityDef* rareRarity = data.FindRarity("rare");
    const RarityDef* epicRarity = data.FindRarity("epic");
    const RarityDef* legendaryRarity = data.FindRarity("legendary");
    const RarityDef* mythicRarity = data.FindRarity("mythic");
    Check(commonRarity != nullptr && uncommonRarity != nullptr && rareRarity != nullptr &&
              epicRarity != nullptr && legendaryRarity != nullptr && mythicRarity != nullptr &&
              commonRarity->TitleSlots == 1 && uncommonRarity->TitleSlots == 2 &&
              rareRarity->TitleSlots == 3 && epicRarity->TitleSlots == 3 &&
              legendaryRarity->TitleSlots == 4 && mythicRarity->TitleSlots == 4,
          "title slots are the rarity row");
    Check(TitleSlotCount(data, "fighter") == 0 && TitleSlotCount(data, "missing") == 0,
          "a class with no rarity, and a missing class, wear no titles");

    ClassDef common;
    common.Rarity = "common";
    Check(FreePointsEarned(data, common, 1) == 0, "level 1 has no free points");
    Check(FreePointsEarned(data, common, 5) == 4, "four steps of a common class are 4");
    Check(FreePointsUnspent(data, common, 5, 1, {}) == 4, "an unsettled floor keeps them unspent");
    Check(FreePointsUnspent(data, common, 5, 5, {}) == 0, "a floor at the current level grants none");
    StatBlock spent;
    spent.Strength = 1;
    Check(FreePointsUnspent(data, common, 6, 5, spent) == 0,
          "the one new point is gone once it is spent");

    ClassDef evolved;
    evolved.EvolvesFrom = "fighter";
    evolved.EvolveLevel = 5;
    evolved.Rarity = "rare";
    Check(FreePointsEarned(data, evolved, 7) == 6,
          "steps before the evolve level use the parent, and later steps use rare");

    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    hero.GrantXp(60);
    Check(hero.Level() == 5 && hero.FreePool() == 0,
          "the fixture classes name no rarity, so the pool stays empty");
}

void TestEvolutionOffers()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    const ClassDef* berserker = data.FindClass("berserker");
    const ClassDef* oathbound = data.FindClass("oathbound");
    Check(berserker != nullptr && berserker->Offer == EvolutionOffer::Guaranteed &&
              oathbound != nullptr && oathbound->Offer == EvolutionOffer::Meld &&
              oathbound->Meld.Op == DeedOp::All,
          "berserker is the guaranteed track and oathbound is the heal meld");

    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    hero.GrantXp(60);
    const std::vector<std::string> plain = hero.ChoiceIds();
    Check(hero.Level() == 5 && plain.size() == 2 && plain[0] == "berserker" &&
              plain[1] == "guardian",
          "with no healing, only the guaranteed paths are offered");
    HabitNote mend;
    mend.Kind = std::string(kHabitHealed);
    mend.Id = "second_wind";
    mend.Amount = 10;
    mend.Tags = {"heal"};
    for (i32 n = 0; n < 4; ++n)
        hero.NoteHabit(mend);
    Check(hero.SystemSkillPending() && hero.SystemSkillOffers().size() == 1 &&
              hero.SystemSkillOffers()[0] == "field_mend",
          "four heals offer the fighter's system skill");
    Check(hero.ChoiceIds().size() == 2, "forty restored HP is still short of a defensive win");
    HabitNote held;
    held.Kind = std::string(kHabitDefensiveWin);
    held.Amount = 1;
    hero.NoteHabit(held);
    hero.NoteHabit(held);
    const std::vector<std::string> melded = hero.ChoiceIds();
    Check(melded.size() == 3 && melded[0] == "berserker" && melded[2] == "oathbound",
          "healed HP and defensive wins add Oathbound and keep Berserker");
    std::string why;
    Check(hero.AcceptSystemSkill("field_mend", why), "the system skill can be taken");
    const std::vector<std::string> granted = hero.GrantedSkillIds();
    Check(granted.size() == 1 && granted[0] == "shield_wall", "the offer grants shield wall");
    Check(hero.Choose("berserker", why) && hero.ClassId() == "berserker",
          "the guaranteed track can still be taken after the meld opened");
}

void TestTagDamage()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    auto hitWolf = [&](bool bonus, ActionResult& out) {
        Battle battle(data, std::make_unique<AgilityRoundModel>());
        StatBlock stats;
        stats.Strength = 20;
        stats.Stamina = 30;
        stats.Agility = 40;
        battle.SetBaseStats(stats);
        if (bonus) {
            TagDamage row;
            row.Tag = "beast";
            row.Percent = 100;
            battle.SetTagDamage({row});
        }
        std::string why;
        if (!battle.Start("fighter", 1, "wolf", why)) {
            Check(false, "the wolf fight starts");
            std::printf("    %s\n", why.c_str());
            return;
        }
        out = battle.UseSkill("strike");
    };
    ActionResult plain;
    ActionResult marked;
    hitWolf(false, plain);
    hitWolf(true, marked);
    Check(plain.Accepted && marked.Accepted && marked.Damage > plain.Damage,
          "a title percent against the foe's tag raises the blow");
}

void TestSaveLedger()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    hero.NoteKill("wolf");
    std::string why;
    Check(hero.AcceptTitle("wolf_cull", why), "the title is accepted before the save");
    hero.GrantXp(8);
    TempDir dir("ascension-system-save");
    RunSave saves(dir.Path);
    RunState run;
    hero.ExportCareer(run.Career);
    Check(saves.Write(run, why), "the ledger writes");
    const RunLoad loaded = saves.Read();
    Check(static_cast<bool>(loaded) && loaded.FileVersion == RunSave::kVersion, "the ledger reads");
    Hero again = StartHero(data);
    Check(again.ImportCareer(loaded.Run.Career, why), "the ledger imports");
    Check(again.System().Titles.size() == 1 && again.System().Titles[0] == "wolf_cull" &&
              again.System().Equipped.empty() && !loaded.Run.Career.EquippedLegacy &&
              !again.TitlePending() &&
              SystemCount(again.System(), SystemEventKind::Kill, "wolf", "") == 1,
          "the owned title, the empty worn list, and the wolf count survive");

    TempDir legacy("ascension-system-v6");
    Emerald::SaveData older;
    older.SetString("class", "fighter");
    older.SetInt("xp", 60);
    Emerald::SaveSystem version6(legacy.Path, 6);
    Check(version6.Save("run", older, "v6"), "a version 6 file is written");
    RunSave migrated(legacy.Path);
    const RunLoad old = migrated.Read();
    Check(static_cast<bool>(old) && old.FileVersion == 6 && old.Run.Career.FreeLegacy &&
              old.Run.Career.System.Counters.empty() && old.Run.Career.System.Titles.empty(),
          "version 6 migrates with an empty ledger and the legacy mark");
    Hero fromOld = StartHero(data);
    Check(fromOld.ImportCareer(old.Run.Career, why), "the version 6 career imports");
    Check(fromOld.Level() == 5 && fromOld.FreeFloor() == 5 && fromOld.FreePool() == 0 &&
              !fromOld.TitlePending(),
          "a migrated save settles free points at the level it already had");
}

void TestCrushSkill()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    Check(SkillTagged(data, "heavy_blow", "crush") && SkillTagged(data, "cleave", "crush") &&
              !SkillTagged(data, "strike", "crush") && !SkillTagged(data, "crushing_slam", "crush"),
          "heavy blow and cleave are crush skills, and strike and the foe's slam are not");

    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    for (i32 n = 0; n < 8; ++n)
        hero.NoteUse("strike");
    Check(SystemCount(hero.System(), SystemEventKind::SkillUse, "", "crush") == 0 &&
              hero.SystemSkillOffers().empty(),
          "strike does not feed the crush skill deed");
    HabitNote blow;
    blow.Kind = std::string(kHabitDealt);
    blow.Id = "heavy_blow";
    blow.Amount = 18;
    blow.Tags = {"crush", "heavy"};
    for (i32 n = 0; n < 3; ++n)
        hero.NoteHabit(blow);
    Check(hero.SystemSkillOffers().empty(), "three landed heavy blows are short of the skill offer");
    hero.NoteHabit(blow);
    Check(hero.SystemSkillOffers().size() == 1 && hero.SystemSkillOffers()[0] == "wide_swing",
          "the fourth landed heavy blow offers Cleave");
    Check(SystemCount(hero.System(), SystemEventKind::Mark, "heavy_blow", "") == 4,
          "landed heavy blows are counted on the skill id");

    SystemState items;
    SystemEvent drink;
    drink.Kind = SystemEventKind::ItemUse;
    drink.Id = "minor_potion";
    drink.Tags = {"crush"};
    drink.Amount = 8;
    DispatchSystem(items, data, "fighter", 1, drink);
    Check(SystemCount(items, SystemEventKind::SkillUse, "", "crush") == 0 &&
              SystemTagCount(items, "crush") == 8 && items.SkillOffers.empty(),
          "an item with the tag does not open the skill deed");

    std::string why;
    Check(hero.AcceptSystemSkill("wide_swing", why), "wide swing can be taken");
    Check(hero.GrantedSkillIds().size() == 1 && hero.GrantedSkillIds()[0] == "cleave",
          "the offer grants cleave");
    HabitNote sweep;
    sweep.Kind = std::string(kHabitDealt);
    sweep.Id = "cleave";
    sweep.Amount = 12;
    sweep.Tags = {"crush"};
    hero.NoteHabit(sweep);
    Check(SystemCount(hero.System(), SystemEventKind::Mark, "cleave", "") == 1,
          "a landed cleave is counted on its own id");

    Hero beasts = StartHero(data);
    beasts.NoteKill("wolf");
    Check(beasts.TitleOffers().size() == 1 && beasts.TitleOffers()[0] == "wolf_cull",
          "one wolf is Wolf Cull and not Beast Hunter");
    for (i32 n = 0; n < 3; ++n)
        beasts.NoteKill("wolf");
    Check(beasts.TitleOffers().size() == 2 && beasts.TitleOffers()[0] == "wolf_cull" &&
              beasts.TitleOffers()[1] == "beast_hunter",
          "the fourth beast opens Beast Hunter on a later kill");
}

void TestDeedRecovery()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    Check(RunSave::kVersion == 9, "the grandfathered offer is save version 9");
    Hero host = StartHero(data);
    if (!host.IsReady())
        return;
    host.GrantXp(60);
    std::string why;
    CareerRecord career;
    host.ExportCareer(career);
    career.System = {};
    SystemCounter crush;
    crush.Key = "mark.tag:heavy_crush";
    crush.Count = 4;
    career.System.Counters.push_back(crush);
    SystemCounter beasts;
    beasts.Key = "kill.tag:beast";
    beasts.Count = 4;
    career.System.Counters.push_back(beasts);
    career.System.FreeFloor = 1;

    TempDir dir("ascension-system-deeds");
    RunSave saves(dir.Path);
    RunState run;
    run.Career = career;
    Check(saves.Write(run, why), "a ledger of counts writes");
    const RunLoad loaded = saves.Read();
    Check(static_cast<bool>(loaded) && loaded.FileVersion == RunSave::kVersion &&
              loaded.Run.Career.System.SkillOffers.empty() &&
              loaded.Run.Career.System.TitleOffers.empty(),
          "the file keeps the counts and does not invent offers");
    Hero again = StartHero(data);
    Check(again.ImportCareer(loaded.Run.Career, why), "the counted ledger imports");
    Check(again.Level() == 5 && again.SystemSkillOffers().size() == 1 &&
              again.SystemSkillOffers()[0] == "wide_swing",
          "a stored crush count offers the new skill on load");
    Check(again.TitleOffers().size() == 1 && again.TitleOffers()[0] == "beast_hunter",
          "a stored beast count offers Beast Hunter and not Wolf Cull");
}

void TestReaver()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    const ClassDef* fighter = data.FindClass("fighter");
    const ClassDef* berserker = data.FindClass("berserker");
    const ClassDef* oathbound = data.FindClass("oathbound");
    const ClassDef* reaver = data.FindClass("reaver");
    Check(fighter != nullptr && berserker != nullptr && oathbound != nullptr && reaver != nullptr,
          "the fighter line has berserker, oathbound, and reaver");
    if (fighter == nullptr || berserker == nullptr || oathbound == nullptr || reaver == nullptr)
        return;
    Check(fighter->SystemSkills.size() == 2 && fighter->SystemSkills[0].Id == "field_mend" &&
              fighter->SystemSkills[1].Id == "wide_swing" &&
              fighter->SystemSkills[1].Skill == "cleave" &&
              fighter->SystemSkills[1].Deed.On == DeedOn::Mark &&
              fighter->SystemSkills[1].Deed.Tag == "heavy_crush" &&
              fighter->SystemSkills[1].Deed.AtLeast == 4,
          "wide swing is a crush skill deed beside the heal deed");
    Check(reaver->Offer == EvolutionOffer::Meld && reaver->Meld.Op == DeedOp::All &&
              reaver->Rarity == "rare" && oathbound->Meld.Op == DeedOp::All &&
              berserker->Offer == EvolutionOffer::Guaranteed,
          "reaver and oathbound are compound melds, and berserker stays guaranteed");
    Check(reaver->Skills.size() == 1 && reaver->Skills[0].Id == "cleave" &&
              reaver->Passives.size() == 1 && reaver->Passives[0].Id == "heft" &&
              berserker->Passives.size() == 1 && berserker->Passives[0].Id == "bloodlust" &&
              oathbound->Passives.size() == 1 && oathbound->Passives[0].Id == "bulwark",
          "reaver grants cleave and heft, not bloodlust or bulwark");
    const SkillDef* heft = data.FindSkill("heft");
    const EffectDef* weight = heft != nullptr ? heft->FindEffect("weight") : nullptr;
    Check(heft != nullptr && heft->Kind == SkillKind::Passive && weight != nullptr &&
              weight->Op == EffectOp::Stat && weight->Stat == "strength" && weight->Amount == 2,
          "heft is a flat +2 strength");
    Check(SkillTagged(data, "heavy_blow", "crush") && SkillTagged(data, "cleave", "crush") &&
              !SkillTagged(data, "strike", "crush") && !SkillTagged(data, "rend", "crush") &&
              !SkillTagged(data, "crushing_slam", "crush") &&
              !SkillTagged(data, "heavy_swipe", "crush"),
          "rend and the foes' heavy swings stay untagged");
    const TitleDef* goblin = data.FindTitle("goblin_slayer");
    Check(goblin != nullptr && goblin->Deed.On == DeedOn::Kill && goblin->Deed.Tag == "goblin" &&
              goblin->Deed.AtLeast == 100,
          "goblin slayer stays at one hundred");

    Hero plain = StartHero(data);
    if (!plain.IsReady())
        return;
    plain.GrantXp(60);
    Check(plain.Level() == 5, "sixty experience is level 5");
    const std::vector<std::string> closed = plain.ChoiceIds();
    Check(closed.size() == 2 && closed[0] == "berserker" && closed[1] == "guardian",
          "with no crush swings, reaver stays closed and the guaranteed paths remain");
    HabitNote strike;
    strike.Kind = std::string(kHabitDealt);
    strike.Id = "strike";
    strike.Amount = 18;
    for (i32 n = 0; n < 8; ++n)
        plain.NoteHabit(strike);
    Check(plain.ChoiceIds().size() == 2 && plain.SystemSkillOffers().empty(),
          "eight landed strikes do not open the crush path");

    Hero crushed = StartHero(data);
    crushed.GrantXp(60);
    HabitNote blow;
    blow.Kind = std::string(kHabitDealt);
    blow.Id = "heavy_blow";
    blow.Amount = 18;
    blow.Tags = {"crush", "heavy"};
    HabitNote finish;
    finish.Kind = std::string(kHabitFinisher);
    finish.Id = "heavy_blow";
    finish.Amount = 1;
    finish.Tags = {"crush"};
    for (i32 n = 0; n < 4; ++n)
        crushed.NoteHabit(blow);
    Check(crushed.SystemSkillOffers().size() == 1 && crushed.SystemSkillOffers()[0] == "wide_swing" &&
              crushed.ChoiceIds().size() == 2,
          "four landed heavy blows offer cleave and are short of the class meld");
    crushed.NoteHabit(finish);
    crushed.NoteHabit(finish);
    const std::vector<std::string> opened = crushed.ChoiceIds();
    Check(opened.size() == 3 && opened[0] == "berserker" && opened[1] == "guardian" &&
              opened[2] == "reaver",
          "heavy crush hits and finishers add reaver and leave oathbound closed");
    std::string why;
    Check(crushed.AcceptSystemSkill("wide_swing", why) && crushed.GrantedSkillIds().size() == 1 &&
              crushed.GrantedSkillIds()[0] == "cleave",
          "wide swing grants cleave");
    Check(crushed.Choose("reaver", why) && crushed.ClassId() == "reaver" &&
              crushed.ChoiceIds().empty() && crushed.SystemSkillOffers().empty(),
          "taking reaver closes the path list, and cleave is already on the class");

    Hero escape = StartHero(data);
    escape.GrantXp(60);
    for (i32 n = 0; n < 4; ++n)
        escape.NoteHabit(blow);
    escape.NoteHabit(finish);
    escape.NoteHabit(finish);
    Check(escape.Choose("berserker", why) && escape.ClassId() == "berserker",
          "berserker can still be taken after reaver opened");

    Hero both = StartHero(data);
    both.GrantXp(60);
    HabitNote mend;
    mend.Kind = std::string(kHabitHealed);
    mend.Amount = 10;
    HabitNote held;
    held.Kind = std::string(kHabitDefensiveWin);
    held.Amount = 1;
    for (i32 n = 0; n < 4; ++n) {
        both.NoteHabit(mend);
        both.NoteHabit(blow);
    }
    both.NoteHabit(held);
    both.NoteHabit(held);
    both.NoteHabit(finish);
    both.NoteHabit(finish);
    const std::vector<std::string> paths = both.ChoiceIds();
    Check(paths.size() == 4 && paths[0] == "berserker" && paths[1] == "guardian" &&
              paths[2] == "oathbound" && paths[3] == "reaver",
          "both melds append after the guaranteed paths, and oathbound stays ahead of reaver");

    SystemState drinks;
    SystemEvent potion;
    potion.Kind = SystemEventKind::ItemUse;
    potion.Id = "minor_potion";
    potion.Tags = {"crush"};
    potion.Amount = 8;
    DispatchSystem(drinks, data, "fighter", 5, potion);
    Check(!EvolutionOffered(drinks, *reaver, 5) &&
              SystemCount(drinks, SystemEventKind::SkillUse, "", "crush") == 0,
          "eight crush potions do not open reaver");

    Battle fight(data, std::make_unique<AgilityRoundModel>());
    Check(fight.Start("reaver", 5, "wolf", why), "a reaver fight starts");
    const StatBlock sheet = data.StatsAt(*reaver, 5);
    Check(fight.Player().Stats.Strength == sheet.Strength + 2 &&
              fight.Player().Stats.Defense == sheet.Defense,
          "heft adds two strength, and bulwark does not");
    bool cleave = false;
    bool rage = false;
    for (const std::string& id : fight.PlayerSkillIds()) {
        if (id == "cleave")
            cleave = true;
        if (id == "rage")
            rage = true;
    }
    Check(cleave && !rage, "reaver swings cleave and does not gain rage");

    Hero wolf = StartHero(data);
    wolf.NoteKill("wolf");
    Check(wolf.TitleOffers().size() == 1 && wolf.TitleOffers()[0] == "wolf_cull",
          "the first wolf is only Wolf Cull");
    wolf.NoteKill("wolf");
    wolf.NoteKill("wolf");
    wolf.NoteKill("dire_wolf");
    Check(wolf.TitleOffers().size() == 2 && wolf.TitleOffers()[0] == "wolf_cull" &&
              wolf.TitleOffers()[1] == "beast_hunter",
          "four beasts open Beast Hunter on a later kill than Wolf Cull");

    Hero bear = StartHero(data);
    const i32 stamina = bear.Attributes().Stamina;
    bear.NoteKill("bear");
    Check(bear.TitleOffers().size() == 1 && bear.TitleOffers()[0] == "bear_cull",
          "the bear opens Bear Cull and not Beast Hunter");
    Check(bear.AcceptTitle("bear_cull", why) && bear.Attributes().Stamina == stamina,
          "Bear Cull is owned and not yet worn");
    Check(bear.TitleSlots() >= 1 && bear.EquipTitle("bear_cull", why) &&
              bear.Attributes().Stamina == stamina + 1,
          "equipping Bear Cull adds one stamina");

    Hero barrow = StartHero(data);
    barrow.NoteKill("tomb_moth");
    Check(barrow.TitleOffers().empty(), "the tomb moth is not a humanoid");
    barrow.NoteKill("bandit");
    barrow.NoteKill("bone_archer");
    Check(barrow.TitleOffers().empty(), "two humanoids are short of Tombwalker");
    barrow.NoteKill("barrow_sentry");
    Check(barrow.TitleOffers().size() == 1 && barrow.TitleOffers()[0] == "tombwalker",
          "the sentry is the third humanoid and not Varn");
    const i32 defense = barrow.Attributes().Defense;
    Check(barrow.AcceptTitle("tombwalker", why) && barrow.Attributes().Defense == defense,
          "Tombwalker is owned and not yet worn");
    Check(barrow.EquipTitle("tombwalker", why) && barrow.Attributes().Defense == defense + 1,
          "equipping Tombwalker adds one defense");
    barrow.NoteKill("oathkeeper_varn");
    Check(barrow.TitleOffers().size() == 1 && barrow.TitleOffers()[0] == "oaths_end",
          "Varn opens Oath's End on its own kill");
    Check(barrow.AcceptTitle("oaths_end", why), "Oath's End can be accepted");
    if (static_cast<i32>(barrow.EquippedTitles().size()) >= barrow.TitleSlots())
        Check(barrow.UnequipTitle("tombwalker", why), "a full bar makes a slot");
    const i32 will = barrow.Attributes().Will;
    Check(barrow.EquipTitle("oaths_end", why) && barrow.Attributes().Will == will + 1,
          "equipping Oath's End adds one will");

    Hero old = StartHero(data);
    old.GrantXp(60);
    CareerRecord career;
    old.ExportCareer(career);
    career.System = {};
    SystemCounter crush;
    crush.Key = "mark.tag:heavy_crush";
    crush.Count = 4;
    career.System.Counters.push_back(crush);
    SystemCounter ends;
    ends.Key = "mark.tag:finisher";
    ends.Count = 2;
    career.System.Counters.push_back(ends);
    SystemCounter blows;
    blows.Key = "mark.tag:heavy_crush";
    blows.Count = 4;
    career.System.Counters.push_back(blows);
    career.System.FreeFloor = old.Level();
    TempDir dir("ascension-system-reaver");
    RunSave saves(dir.Path);
    RunState run;
    run.Career = career;
    Check(saves.Write(run, why), "a crush ledger writes");
    const RunLoad loaded = saves.Read();
    Check(static_cast<bool>(loaded) && loaded.FileVersion == RunSave::kVersion,
          "a new ledger writes the current save version");
    Hero recovered = StartHero(data);
    Check(recovered.ImportCareer(loaded.Run.Career, why), "the crush ledger imports");
    const std::vector<std::string> recoveredPaths = recovered.ChoiceIds();
    Check(recovered.Level() == 5 && recovered.SystemSkillOffers().size() == 1 &&
              recovered.SystemSkillOffers()[0] == "wide_swing" && recoveredPaths.size() == 3 &&
              recoveredPaths[2] == "reaver",
          "stored crush uses offer cleave and reaver on load");
}

void NoteHexed(Hero& hero, i32 count)
{
    HabitNote curse;
    curse.Kind = std::string(kHabitStatus);
    curse.Id = "hexed";
    curse.Amount = 1;
    for (i32 n = 0; n < count; ++n)
        hero.NoteHabit(curse);
}

void NoteAfflictedWins(Hero& hero, i32 count)
{
    HabitNote win;
    win.Kind = std::string(kHabitAfflictedWin);
    win.Amount = 1;
    for (i32 n = 0; n < count; ++n)
        hero.NoteHabit(win);
}

void QualifyHexbound(Hero& hero)
{
    NoteHexed(hero, 6);
    NoteAfflictedWins(hero, 2);
}

bool SpendPool(Hero& hero, std::string_view statId, std::string& error)
{
    bool spent = true;
    while (hero.ClassPool() > 0 && spent)
        spent = hero.SpendClassPoint(statId, error);
    return spent && hero.ClassPool() == 0;
}

void TestHexbound()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    const ClassDef* mage = data.FindClass("mage");
    const ClassDef* elementalist = data.FindClass("elementalist");
    const ClassDef* warlock = data.FindClass("warlock");
    const ClassDef* hexbound = data.FindClass("hexbound");
    Check(mage != nullptr && elementalist != nullptr && warlock != nullptr && hexbound != nullptr,
          "the mage line has elementalist, warlock, and hexbound");
    if (mage == nullptr || elementalist == nullptr || warlock == nullptr || hexbound == nullptr)
        return;
    Check(hexbound->Offer == EvolutionOffer::Meld && hexbound->EvolvesFrom == "mage" &&
              hexbound->EvolveLevel == 5 && hexbound->Meld.Op == DeedOp::All &&
              hexbound->Rarity == "rare" && elementalist->Offer == EvolutionOffer::Guaranteed &&
              warlock->Offer == EvolutionOffer::Guaranteed,
          "hexbound is a compound meld, and the mage tracks stay guaranteed");
    Check(hexbound->Bonus.Intellect == 3 && hexbound->Bonus.Will == 3 && hexbound->Bonus.Stamina == 2 &&
              hexbound->Skills.size() == 1 && hexbound->Skills[0].Id == "malison" &&
              hexbound->Passives.size() == 1 && hexbound->Passives[0].Id == "hexcraft",
          "hexbound adds intellect, will, and stamina, then malison and hexcraft");
    const SkillDef* malison = data.FindSkill("malison");
    const SkillDef* hexcraft = data.FindSkill("hexcraft");
    const EffectDef* hit = malison != nullptr ? malison->FindEffect("hit") : nullptr;
    const EffectDef* deep = malison != nullptr ? malison->FindEffect("deep") : nullptr;
    const EffectDef* blight = malison != nullptr ? malison->FindEffect("blight") : nullptr;
    const EffectDef* mind = hexcraft != nullptr ? hexcraft->FindEffect("mind") : nullptr;
    Check(malison != nullptr && malison->Kind == SkillKind::Active && malison->School == "arcane" &&
              malison->FocusCost == 3 && hit != nullptr && hit->Power == 8 && deep != nullptr &&
              deep->Power == 12 && deep->IfTargetHas.has_value() && *deep->IfTargetHas == "hexed" &&
              blight != nullptr && blight->Status.has_value() && *blight->Status == "hexed",
          "malison is a cost-3 arcane curse that hits harder on a hexed foe");
    Check(hexcraft != nullptr && hexcraft->Kind == SkillKind::Passive && mind != nullptr &&
              mind->Op == EffectOp::Stat && mind->Stat == "intellect" && mind->Amount == 2,
          "hexcraft is a flat +2 intellect");
    Check(TitleSlotCount(data, "hexbound") == 3, "rare hexbound wears three titles");

    Hero plain = StartHero(data);
    if (!plain.IsReady())
        return;
    std::string why;
    Check(plain.AdoptStarter("mage", why), "the hero can start as a mage");
    plain.GrantXp(60);
    const std::vector<std::string> closed = plain.ChoiceIds();
    Check(plain.Level() == 5 && closed.size() == 2 && closed[0] == "elementalist" &&
              closed[1] == "warlock",
          "with no hexed marks, only the guaranteed mage paths are offered");
    for (i32 n = 0; n < 8; ++n)
        plain.NoteUse("hex");
    Check(plain.ChoiceIds().size() == 2 &&
              SystemCount(plain.System(), SystemEventKind::Mark, "hexed", "") == 0,
          "eight hex casts that never land do not open hexbound");
    NoteHexed(plain, 5);
    NoteAfflictedWins(plain, 2);
    Check(plain.ChoiceIds().size() == 2, "five hexed marks are short of the class meld");
    HabitNote marked;
    marked.Kind = std::string(kHabitStatus);
    marked.Id = "marked";
    marked.Amount = 1;
    for (i32 n = 0; n < 8; ++n)
        plain.NoteHabit(marked);
    Check(plain.ChoiceIds().size() == 2, "marked foes do not open the hexed meld");

    Hero cursed = StartHero(data);
    Check(cursed.AdoptStarter("mage", why), "a second mage starts");
    cursed.GrantXp(60);
    QualifyHexbound(cursed);
    const std::vector<std::string> opened = cursed.ChoiceIds();
    Check(opened.size() == 3 && opened[0] == "elementalist" && opened[1] == "warlock" &&
              opened[2] == "hexbound",
          "landed curses and afflicted wins add hexbound beside the guaranteed mage paths");
    Check(NoticeNames(cursed.TakeNotices(), "Hexbound"), "the System names the meld");
    Check(cursed.Choose("elementalist", why) && cursed.ClassId() == "elementalist",
          "elementalist can still be taken after hexbound opened");

    Hero escape = StartHero(data);
    Check(escape.AdoptStarter("mage", why), "a third mage starts");
    escape.GrantXp(60);
    QualifyHexbound(escape);
    Check(escape.Choose("warlock", why) && escape.ClassId() == "warlock",
          "warlock can still be taken after hexbound opened");

    Hero taken = StartHero(data);
    Check(taken.AdoptStarter("mage", why), "a fourth mage starts");
    taken.GrantXp(60);
    QualifyHexbound(taken);
    const StatBlock before = taken.Attributes();
    Check(taken.Choose("hexbound", why) && taken.ClassId() == "hexbound" &&
              taken.ChoiceIds().empty(),
          "taking hexbound closes the path list");
    const StatBlock sheet = data.StatsAt(*hexbound, 5);
    const StatBlock after = taken.Attributes();
    Check(after.Intellect == sheet.Intellect && after.Will == sheet.Will &&
              after.Stamina == sheet.Stamina && after.Intellect == before.Intellect + 3 &&
              after.Will == before.Will + 3 && after.Stamina == before.Stamina + 2,
          "hexbound adds its bonus on top of the mage sheet");
    Check(taken.TitleSlots() == 3, "the evolved mage wears the rare title bar");
    bool ember = false;
    bool hex = false;
    bool aegis = false;
    bool curseSkill = false;
    bool cinder = false;
    bool wither = false;
    for (const std::string& id : taken.SkillIds()) {
        if (id == "ember")
            ember = true;
        if (id == "hex")
            hex = true;
        if (id == "aegis")
            aegis = true;
        if (id == "malison")
            curseSkill = true;
        if (id == "cinder")
            cinder = true;
        if (id == "wither")
            wither = true;
    }
    Check(ember && hex && aegis && curseSkill && !cinder && !wither,
          "hexbound keeps the mage spells and adds malison");

    Battle fight(data, std::make_unique<AgilityRoundModel>());
    Check(fight.Start("hexbound", 5, "wolf", why), "a hexbound fight starts");
    Check(fight.Player().Stats.Intellect == sheet.Intellect + 2 &&
              fight.Player().Stats.Will == sheet.Will,
          "hexcraft adds two intellect, and attunement does not");
    bool fightMalison = false;
    bool fightCinder = false;
    for (const std::string& id : fight.PlayerSkillIds()) {
        if (id == "malison")
            fightMalison = true;
        if (id == "cinder")
            fightCinder = true;
    }
    Check(fightMalison && !fightCinder, "hexbound casts malison and does not gain cinder");

    TempDir dir("ascension-system-hexbound");
    RunSave saves(dir.Path);
    RunState run;
    taken.ExportCareer(run.Career);
    Check(saves.Write(run, why), "the hexbound career writes");
    const RunLoad loaded = saves.Read();
    Check(static_cast<bool>(loaded) && loaded.FileVersion == RunSave::kVersion,
          "the hexbound save reads");
    Hero again = StartHero(data);
    Check(again.ImportCareer(loaded.Run.Career, why), "the hexbound career imports");
    Check(again.ClassId() == "hexbound" && again.Level() == 5 &&
              again.Attributes().Intellect == after.Intellect &&
              again.Attributes().Will == after.Will && again.Attributes().Stamina == after.Stamina &&
              SystemCount(again.System(), SystemEventKind::Mark, "hexed", "") == 6 &&
              again.TitleSlots() == 3,
          "class, stats, hexed marks, and rare slots survive save and load");
    bool loadedMalison = false;
    for (const std::string& id : again.SkillIds()) {
        if (id == "malison")
            loadedMalison = true;
    }
    Check(loadedMalison, "malison is still granted after the load");

    Hero pending = StartHero(data);
    Check(pending.AdoptStarter("mage", why), "a mage waiting on the choice starts");
    pending.GrantXp(60);
    QualifyHexbound(pending);
    CareerRecord waiting;
    pending.ExportCareer(waiting);
    TempDir openDir("ascension-system-hexbound-open");
    RunSave openSaves(openDir.Path);
    RunState openRun;
    openRun.Career = waiting;
    Check(openSaves.Write(openRun, why), "an unchosen hexbound offer writes");
    const RunLoad openLoaded = openSaves.Read();
    Hero resumed = StartHero(data);
    Check(static_cast<bool>(openLoaded) && resumed.ImportCareer(openLoaded.Run.Career, why),
          "the unchosen offer imports");
    const std::vector<std::string> resumedPaths = resumed.ChoiceIds();
    Check(resumed.ClassId() == "mage" && resumed.Level() == 5 && resumedPaths.size() == 3 &&
              resumedPaths[2] == "hexbound",
          "a loaded mage still sees hexbound beside the guaranteed paths");

    Hero reset = StartHero(data);
    Check(reset.AdoptStarter("mage", why), "a mage ready to reset starts");
    reset.GrantXp(60);
    reset.NoteUse("hex");
    reset.NoteUse("hex");
    reset.NoteUse("hex");
    QualifyHexbound(reset);
    Check(reset.UsesOf("hex") == 3 && reset.ChoiceIds().size() == 3, "the meld is open before a reset");
    Check(reset.ResetBuild(why) && reset.UsesOf("hex") == 0 && reset.ChoosingStarter() &&
              reset.Level() == 5 &&
              SystemCount(reset.System(), SystemEventKind::Mark, "hexed", "") == 6,
          "reset clears ranks, keeps the level, and leaves the hexed ledger");
    Check(reset.ChooseStarter("mage", why) && SpendPool(reset, "intellect", why),
          "the reset mage spends the pooled class points");
    const std::vector<std::string> resetPaths = reset.ChoiceIds();
    Check(resetPaths.size() == 3 && resetPaths[0] == "elementalist" && resetPaths[1] == "warlock" &&
              resetPaths[2] == "hexbound",
          "after a reset the stored hexed marks still open hexbound");
    Check(reset.Choose("hexbound", why) && reset.ClassId() == "hexbound",
          "hexbound can be taken after the reset");
    Check(!reset.ResetBuild(why), "a reset is refused once hexbound is taken");

    Hero fighter = StartHero(data);
    fighter.GrantXp(60);
    NoteHexed(fighter, 8);
    const std::vector<std::string> fighterPaths = fighter.ChoiceIds();
    Check(fighterPaths.size() == 2 && fighterPaths[0] == "berserker" &&
              fighterPaths[1] == "guardian",
          "eight hexed marks do not open a fighter meld");
    Hero rogue = StartHero(data);
    Check(rogue.AdoptStarter("rogue", why), "a rogue starts");
    rogue.GrantXp(60);
    NoteHexed(rogue, 8);
    Check(rogue.ChoiceIds().size() == 2, "eight hexed marks leave the rogue on the guaranteed pair");
    Hero cleric = StartHero(data);
    Check(cleric.AdoptStarter("cleric", why), "a cleric starts");
    cleric.GrantXp(60);
    NoteHexed(cleric, 8);
    Check(cleric.ChoiceIds().size() == 2, "eight hexed marks leave the cleric on the guaranteed pair");

    Hero landed = StartHero(data);
    Check(landed.AdoptStarter("mage", why), "a mage can curse in a fight");
    landed.GrantXp(60);
    i32 curses = 0;
    for (i32 fightNo = 0; fightNo < 8 && curses < 8; ++fightNo) {
        Battle curseFight(data, std::make_unique<AgilityRoundModel>());
        Check(curseFight.Start("mage", 5, "wolf", why), "a mage can hex a wolf");
        for (i32 step = 0; step < 20 && curseFight.Result() == BattleResult::Ongoing && curses < 8;
             ++step) {
            if (curseFight.Actor() != CombatantSide::Player) {
                curseFight.EnemyAct();
                continue;
            }
            const ActionResult cast = curseFight.UseSkill("hex");
            if (!cast.Accepted) {
                curseFight.Wait();
                continue;
            }
            landed.NoteUse("hex");
            for (const HabitNote& note : curseFight.Habits()) {
                if (note.Kind != std::string(kHabitStatus) || note.Id != "hexed")
                    continue;
                landed.NoteHabit(note);
                ++curses;
            }
            curseFight.ClearHabits();
        }
    }
    NoteAfflictedWins(landed, 2);
    Check(curses >= 6 && HasId(landed.ChoiceIds(), "hexbound"),
          "landed hexes and afflicted wins from the fight open hexbound");
}

void TestTitleSheet()
{
    TitleSheet sheet;
    sheet.Open = true;
    Check(ApplyTitleSheet(sheet, kMoveEast, 1, 0, 1) == TitleSheetStep::None && sheet.Column == 1 &&
              sheet.Row == 0,
          "east moves from the worn slots to the owned titles");
    Check(ApplyTitleSheet(sheet, kConfirm, 1, 0, 1) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::Equip,
          "confirm on an owned title arms equip");
    Check(ApplyTitleSheet(sheet, kCancel, 1, 0, 1) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::None,
          "cancel leaves the ask and stays on the sheet");
    Check(ApplyTitleSheet(sheet, kConfirm, 1, 0, 1) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::Equip,
          "confirm arms the equip again");
    Check(ApplyTitleSheet(sheet, kConfirm, 1, 0, 1) == TitleSheetStep::Equip &&
              sheet.Ask == TitleAsk::None && sheet.Open,
          "the second confirm equips the marked owned title");
    Check(ApplyTitleSheet(sheet, kMoveWest, 1, 1, 0) == TitleSheetStep::None && sheet.Column == 0,
          "west returns to the worn slots");
    Check(ApplyTitleSheet(sheet, kUnequip, 1, 1, 0) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::Unequip,
          "unequip arms take-off on a filled slot");
    Check(ApplyTitleSheet(sheet, kConfirm, 1, 1, 0) == TitleSheetStep::Unequip,
          "the second confirm takes the title off");
    sheet.Open = true;
    sheet.Column = 0;
    sheet.Row = 1;
    Check(ApplyTitleSheet(sheet, kConfirm, 2, 1, 0) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::None,
          "an empty slot does not arm take-off");
    sheet.Open = true;
    sheet.Column = 1;
    sheet.Row = 0;
    sheet.Ask = TitleAsk::None;
    Check(ApplyTitleSheet(sheet, kConfirm, 1, 1, 1) == TitleSheetStep::None &&
              sheet.Ask == TitleAsk::None,
          "a full bar does not arm equip");
    Check(ApplyTitleSheet(sheet, kCancel, 2, 1, 0) == TitleSheetStep::Back && !sheet.Open,
          "cancel from the sheet returns to camp");
    sheet.Open = true;
    Check(ApplyTitleSheet(sheet, kMenu, 1, 0, 0) == TitleSheetStep::Close && !sheet.Open,
          "menu closes camp from the sheet");
    Check(TitleLine("Equip {name}?", "Wolf Cull") == "Equip Wolf Cull?",
          "the equip question takes the title name");
}

void TestTitleEquip()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    const RarityDef* common = data.FindRarity("common");
    const RarityDef* uncommon = data.FindRarity("uncommon");
    Check(common != nullptr && uncommon != nullptr && common->TitleSlots >= 1 &&
              TitleSlotCount(data, "fighter") == common->TitleSlots &&
              TitleSlotCount(data, "berserker") == uncommon->TitleSlots &&
              TitleSlotCount(data, "missing") == 0,
          "a class wears as many titles as its rarity row");
    Check(!data.GetTitleLabels().Open.empty() && !data.GetTitleLabels().EquipAsk.empty() &&
              !data.GetTitleLabels().UnequipAsk.empty(),
          "the title sheet words load from titles.json");

    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    const i32 strength = hero.Attributes().Strength;
    const i32 agility = hero.Attributes().Agility;
    for (i32 n = 0; n < 4; ++n)
        hero.NoteKill("wolf");
    std::string why;
    Check(hero.AcceptTitle("wolf_cull", why) && hero.AcceptTitle("beast_hunter", why),
          "Wolf Cull and Beast Hunter can be owned");
    Check(hero.Attributes().Strength == strength && hero.Attributes().Agility == agility,
          "owned titles do not change the sheet");
    Check(hero.EquipTitle("wolf_cull", why) && hero.TitleEquipped("wolf_cull") &&
              hero.Attributes().Strength == strength + 1,
          "equipping Wolf Cull adds one strength");
    const bool both = hero.EquipTitle("beast_hunter", why);
    if (hero.TitleSlots() >= 2) {
        Check(both && hero.Attributes().Agility == agility + 1,
              "a second slot wears Beast Hunter");
    } else {
        Check(!both && hero.Attributes().Agility == agility && !hero.TitleEquipped("beast_hunter"),
              "a full bar refuses another title");
        Check(hero.UnequipTitle("wolf_cull", why) && hero.Attributes().Strength == strength,
              "taking Wolf Cull off returns the strength");
        Check(hero.EquipTitle("beast_hunter", why) && hero.Attributes().Agility == agility + 1 &&
                  !hero.TitleEquipped("wolf_cull"),
              "the open slot can wear Beast Hunter instead");
        Check(hero.UnequipTitle("beast_hunter", why) && hero.EquipTitle("wolf_cull", why),
              "Wolf Cull goes back on so the later clamp keeps it");
    }
    TitleFact fact;
    Check(hero.TitleFactFor("wolf_cull", fact) && fact.Owned && fact.Equipped && fact.Slot == 0 &&
              fact.Name == "Wolf Cull" && !fact.Bonus.empty() && fact.Bonus[0].Amount == 1,
          "the query reports the worn title, its slot, and its bonus");
    Check(hero.OwnsTitle("beast_hunter"), "Beast Hunter stays owned");

    hero.GrantXp(60);
    Check(hero.Level() == 5 && hero.Choose("berserker", why), "berserker can be chosen");
    const i32 wider = hero.TitleSlots();
    Check(wider == uncommon->TitleSlots, "the new class uses its own rarity's slots");
    if (!hero.TitleEquipped("beast_hunter") &&
        static_cast<i32>(hero.EquippedTitles().size()) < wider)
        Check(hero.EquipTitle("beast_hunter", why), "a new slot can wear Beast Hunter");
    const i32 wornBefore = static_cast<i32>(hero.EquippedTitles().size());
    Check(hero.AdoptStarter("fighter", why), "the build can return to fighter");
    Check(static_cast<i32>(hero.EquippedTitles().size()) <= hero.TitleSlots() &&
              hero.OwnsTitle("wolf_cull") && hero.OwnsTitle("beast_hunter"),
          "a smaller bar takes off the newest titles and keeps them owned");
    if (wider > hero.TitleSlots()) {
        Check(static_cast<i32>(hero.EquippedTitles().size()) < wornBefore &&
                  hero.TitleEquipped("wolf_cull"),
              "the titles worn first stay when the bar shrinks");
    }
    const i32 settled = hero.Attributes().Strength;
    if (hero.TitleEquipped("wolf_cull")) {
        Check(hero.UnequipTitle("wolf_cull", why) && hero.Attributes().Strength == settled - 1,
              "taking Wolf Cull off after a class change removes its strength");
    } else {
        Check(hero.EquipTitle("wolf_cull", why) && hero.Attributes().Strength == settled + 1,
              "equipping Wolf Cull after a class change adds its strength");
    }

    TempDir kept("ascension-title-equip");
    RunSave saves(kept.Path);
    RunState run;
    hero.ExportCareer(run.Career);
    Check(saves.Write(run, why), "the worn titles write");
    const RunLoad loaded = saves.Read();
    Check(static_cast<bool>(loaded) && !loaded.Run.Career.EquippedLegacy &&
              loaded.Run.Career.System.Equipped == hero.EquippedTitles(),
          "the worn list round-trips, and a written file is not a legacy equip");
    Hero again = StartHero(data);
    Check(again.ImportCareer(loaded.Run.Career, why) &&
              again.EquippedTitles() == hero.EquippedTitles() &&
              again.Attributes().Strength == hero.Attributes().Strength,
          "a loaded run wears the same titles");

    TempDir legacy("ascension-title-legacy");
    Emerald::SaveData older;
    older.SetString("class", "fighter");
    older.SetInt("title.count", 1);
    older.SetString("title.0", "wolf_cull");
    Emerald::SaveSystem version7(legacy.Path, 7);
    Check(version7.Save("run", older, "v7"), "a version 7 file with no worn list is written");
    RunSave migrated(legacy.Path);
    const RunLoad old = migrated.Read();
    Check(static_cast<bool>(old) && old.FileVersion == 7 && old.Run.Career.EquippedLegacy &&
              old.Run.Career.System.Equipped.empty() && old.Run.Career.System.Titles.size() == 1,
          "a missing worn list is marked and not invented in the file");
    Hero fromOld = StartHero(data);
    const i32 bare = fromOld.Attributes().Strength;
    Check(fromOld.ImportCareer(old.Run.Career, why), "the legacy career imports");
    Check(fromOld.OwnsTitle("wolf_cull") && fromOld.TitleEquipped("wolf_cull") &&
              fromOld.Attributes().Strength == bare + 1,
          "a save from before slots wears the owned title when a slot is open");

    TempDir bareFile("ascension-title-empty");
    Emerald::SaveData emptyWorn;
    emptyWorn.SetString("class", "fighter");
    emptyWorn.SetInt("title.count", 1);
    emptyWorn.SetString("title.0", "wolf_cull");
    emptyWorn.SetInt("titleEquip.count", 0);
    Emerald::SaveSystem explicitNone(bareFile.Path, 7);
    Check(explicitNone.Save("run", emptyWorn, "v7"), "a worn count of zero is written");
    const RunLoad none = RunSave(bareFile.Path).Read();
    Hero unworn = StartHero(data);
    Check(static_cast<bool>(none) && !none.Run.Career.EquippedLegacy &&
              unworn.ImportCareer(none.Run.Career, why) && unworn.OwnsTitle("wolf_cull") &&
              !unworn.TitleEquipped("wolf_cull") && unworn.Attributes().Strength == bare,
          "a stored empty worn list stays empty");
}

bool HasId(const std::vector<std::string>& ids, std::string_view id)
{
    for (const std::string& have : ids) {
        if (have == id)
            return true;
    }
    return false;
}

bool NoticeNames(const std::vector<std::string>& lines, std::string_view name)
{
    for (const std::string& line : lines) {
        if (line.find(name) != std::string::npos)
            return true;
    }
    return false;
}

void TestDeedCompounds()
{
    SystemState state;
    DeedDef crush;
    crush.On = DeedOn::Skill;
    crush.Tag = "crush";
    crush.AtLeast = 2;
    DeedDef worn;
    worn.On = DeedOn::Title;
    worn.Id = "wolf_cull";
    worn.Worn = true;
    DeedDef both;
    both.Op = DeedOp::All;
    both.Parts.push_back(crush);
    both.Parts.push_back(worn);
    Check(!DeedHolds(state, "fighter", 1, both), "an empty ledger meets neither part");

    SystemCounter swings;
    swings.Key = "skill.tag:crush";
    swings.Count = 2;
    state.Counters.push_back(swings);
    Check(!DeedHolds(state, "fighter", 1, both), "the swings are not enough without the title");
    state.Titles.push_back("wolf_cull");
    Check(!DeedHolds(state, "fighter", 1, both), "an owned title is not a worn one");
    state.Equipped.push_back("wolf_cull");
    Check(DeedHolds(state, "fighter", 1, both), "all holds when every part holds");

    DeedDef mage;
    mage.On = DeedOn::Class;
    mage.Id = "mage";
    DeedDef either;
    either.Op = DeedOp::Any;
    either.Parts.push_back(mage);
    either.Parts.push_back(crush);
    Check(DeedHolds(state, "cleric", 1, either), "any holds on the crush part");
    DeedDef denied;
    denied.Op = DeedOp::Not;
    denied.Parts.push_back(mage);
    Check(DeedHolds(state, "fighter", 1, denied), "not flips a class the hero is not");
    Check(!DeedHolds(state, "mage", 1, denied), "not rejects the class the hero is");

    DeedDef level;
    level.On = DeedOn::Level;
    level.AtLeast = 4;
    Check(!DeedHolds(state, "fighter", 9, level), "a level deed reads the ledger, not the argument");
    SystemCounter reached;
    reached.Key = "level";
    reached.Count = 4;
    state.Counters.push_back(reached);
    Check(DeedHolds(state, "fighter", 1, level), "a stored level still meets a level deed");
}

void TestHabitCounts()
{
    Database data = Sample();
    if (!data.IsLoaded())
        return;
    SystemState state;
    HabitNote blocked;
    blocked.Kind = std::string(kHabitBlocked);
    blocked.Id = "brace";
    blocked.Amount = 9;
    blocked.Tags = {"defense", "guard"};
    NoteHabit(state, data, "fighter", 1, blocked);
    NoteHabit(state, data, "fighter", 1, blocked);
    Check(SystemCount(state, SystemEventKind::Mark, "", "blocked") == 2, "each block counts once");
    Check(SystemCount(state, SystemEventKind::Mark, "", "defense") == 2,
          "the guard's tags ride the mark");
    Check(SystemCount(state, SystemEventKind::Mark, "brace", "") == 2, "the skill id is counted");

    HabitNote light;
    light.Kind = std::string(kHabitDealt);
    light.Amount = 4;
    NoteHabit(state, data, "fighter", 1, light);
    Check(SystemCount(state, SystemEventKind::Mark, "", "heavy") == 0, "a small blow is not heavy");
    HabitNote heavy;
    heavy.Kind = std::string(kHabitDealt);
    heavy.Amount = 16;
    heavy.Tags = {"heavy"};
    NoteHabit(state, data, "fighter", 1, heavy);
    Check(SystemCount(state, SystemEventKind::Mark, "", "heavy") == 1, "a blow tagged heavy is heavy");

    HabitNote gold;
    gold.Kind = std::string(kHabitGold);
    gold.Amount = 40;
    NoteHabit(state, data, "fighter", 1, gold);
    Check(SystemCount(state, SystemEventKind::Mark, "", "gold") == 40, "gold adds its amount");

    HabitNote region;
    region.Kind = std::string(kHabitRegion);
    region.Id = "hub";
    region.Amount = 1;
    NoteHabit(state, data, "fighter", 1, region);
    NoteHabit(state, data, "fighter", 1, region);
    Check(SystemCount(state, SystemEventKind::Mark, "hub", "") == 1, "a region is counted once");
    Check(SystemCount(state, SystemEventKind::Mark, "", "region") == 1,
          "the region tag counts distinct maps");

    HabitNote step;
    step.Kind = std::string(kHabitStep);
    step.Amount = 1;
    NoteHabit(state, data, "fighter", 1, step);
    NoteHabit(state, data, "fighter", 1, step);
    Check(SystemCount(state, SystemEventKind::Mark, "", "step") == 2, "steps add");
}

void TestModifierStack()
{
    std::vector<Modifier> mods;
    Modifier flat;
    flat.Kind = ModKind::StatFlat;
    flat.Stat = "strength";
    flat.Amount = 1;
    mods.push_back(flat);
    flat.Amount = 2;
    mods.push_back(flat);
    Modifier percent;
    percent.Kind = ModKind::StatPercent;
    percent.Stat = "strength";
    percent.Amount = 10;
    mods.push_back(percent);
    Modifier versus;
    versus.Kind = ModKind::DamageTag;
    versus.Stat = "humanoid";
    versus.Amount = 10;
    mods.push_back(versus);
    versus.Amount = 5;
    mods.push_back(versus);
    Modifier xp;
    xp.Kind = ModKind::XpPercent;
    xp.Amount = 10;
    mods.push_back(xp);
    Modifier gold;
    gold.Kind = ModKind::GoldPercent;
    gold.Amount = 5;
    mods.push_back(gold);
    Modifier drop;
    drop.Kind = ModKind::DropPercent;
    drop.Amount = 5;
    mods.push_back(drop);

    const ModifierStack stack = StackModifiers(mods);
    Check(stack.Flat.Strength == 3 && stack.Percent.Strength == 10, "flats and percents add");
    Check(stack.Damage.size() == 1 && stack.Damage[0].Tag == "humanoid" && stack.Damage[0].Percent == 15,
          "damage against one tag is one row");
    Check(stack.XpPercent == 10 && stack.GoldPercent == 5 && stack.DropPercent == 5,
          "reward percents add");
    StatBlock stats;
    stats.Strength = 10;
    ApplyTitleModifiers(stats, stack);
    Check(stats.Strength == 14, "percent of the base, then the flat");
    Check(ScaleByPercent(60, 0) == 60 && ScaleByPercent(60, 10) == 66, "a reward percent scales");

    Database data = Sample();
    if (!data.IsLoaded())
        return;
    SystemState worn;
    worn.Titles.push_back("goblin_slayer");
    worn.Equipped.push_back("goblin_slayer");
    const std::vector<TagDamage> rows = TitleTagDamage(data, worn);
    Check(rows.size() == 1 && rows[0].Tag == "humanoid" && rows[0].Percent == 10,
          "an old damage bonus still stacks as one tag row");
    worn.Equipped[0] = "wolf_cull";
    StatBlock sheet;
    sheet.Strength = 8;
    ApplyTitleModifiers(sheet, TitleModifiers(data, worn));
    Check(sheet.Strength == 9, "an old flat bonus is still one strength");
}

void ReplaceFile(const fs::path& path, std::string_view from, std::string_view to)
{
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const auto at = text.find(from);
    Check(at != std::string::npos, "the fixture text is present");
    if (at == std::string::npos)
        return;
    text.replace(at, from.size(), to);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

void TestDeedJson()
{
    TempDir dir("ascension-deed-json");
    std::error_code error;
    fs::remove_all(dir.Path, error);
    fs::copy(kSample, dir.Path, fs::copy_options::recursive, error);
    Check(!error, "the sample data copies");
    if (error)
        return;
    const fs::path titles = dir.Path / "titles.json";
    ReplaceFile(titles, "\"deed\": { \"on\": \"kill\", \"id\": \"wolf\", \"atLeast\": 1 }",
                "\"deed\": { \"all\": [ { \"on\": \"kill\", \"id\": \"wolf\", \"atLeast\": 1 }, "
                "{ \"not\": { \"on\": \"class\", \"id\": \"guardian\" } } ] }");
    Database data = LoadDir(dir.Path, "a compound deed loads");
    if (!data.IsLoaded())
        return;
    const TitleDef* wolf = data.FindTitle("wolf_cull");
    Check(wolf != nullptr && wolf->Deed.Op == DeedOp::All && wolf->Deed.Parts.size() == 2,
          "the wolf deed is all of two parts");
    SystemState fighter;
    SystemEvent kill;
    kill.Kind = SystemEventKind::Kill;
    kill.Id = "wolf";
    kill.Amount = 1;
    DispatchSystem(fighter, data, "fighter", 1, kill);
    Check(HasId(fighter.TitleOffers, "wolf_cull"), "a fighter who is not a guardian earns it");
    SystemState guardian;
    DispatchSystem(guardian, data, "guardian", 1, kill);
    Check(!HasId(guardian.TitleOffers, "wolf_cull"), "the not keeps a guardian from the title");

    ReplaceFile(titles, "\"all\": [ { \"on\": \"kill\", \"id\": \"wolf\", \"atLeast\": 1 }, "
                        "{ \"not\": { \"on\": \"class\", \"id\": \"guardian\" } } ]",
                "\"all\": []");
    Database rejected(dir.Path);
    DataError why;
    Check(!rejected.Load(&why), "an empty all is rejected");
}

void TestPlaystyleTitles()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    const ClassDef* oathbound = data.FindClass("oathbound");
    const ClassDef* templar = data.FindClass("templar");
    Check(oathbound != nullptr && templar != nullptr && oathbound->Offer == EvolutionOffer::Meld &&
              oathbound->EvolvesFrom == "fighter" && oathbound->Meld.Op == DeedOp::All &&
              templar->Offer == EvolutionOffer::Guaranteed &&
              templar->EvolvesFrom == "cleric",
          "oathbound is the fighter heal meld, and templar is the cleric's own path");
    if (oathbound == nullptr || templar == nullptr)
        return;
    Check(!oathbound->Skills.empty() && !templar->Skills.empty() &&
              oathbound->Skills[0].Id != templar->Skills[0].Id,
          "the two paladin paths do not grant the same skill");
    Check(SkillTagged(data, "brace", "defense") && SkillTagged(data, "slip", "evade") &&
              SkillTagged(data, "aegis", "ward"),
          "guard, evade, and ward are tags on the skills");

    Hero crushed = StartHero(data);
    if (!crushed.IsReady())
        return;
    HabitNote blow;
    blow.Kind = std::string(kHabitDealt);
    blow.Id = "heavy_blow";
    blow.Amount = 18;
    blow.Tags = {"crush", "heavy"};
    for (i32 n = 0; n < 5; ++n)
        crushed.NoteHabit(blow);
    Check(!HasId(crushed.TitleOffers(), "crusher"), "five landed heavy blows are short of Crusher");
    crushed.NoteHabit(blow);
    Check(HasId(crushed.TitleOffers(), "crusher"), "the sixth landed heavy blow earns Crusher");
    const std::vector<std::string> told = crushed.TakeNotices();
    Check(NoticeNames(told, "Crusher") && NoticeNames(told, "Cleave"),
          "the System names the title and the skill it unlocked");

    Hero guarded = StartHero(data);
    HabitNote brace;
    brace.Kind = std::string(kHabitBlocked);
    brace.Id = "brace";
    brace.Amount = 4;
    brace.Tags = {"defense"};
    for (i32 n = 0; n < 2; ++n)
        guarded.NoteHabit(brace);
    Check(!HasId(guarded.TitleOffers(), "warden"), "two blocks are short of Warden");
    guarded.NoteHabit(brace);
    Check(HasId(guarded.TitleOffers(), "warden"), "three blocks earn Warden");

    Hero blocked = StartHero(data);
    HabitNote stop;
    stop.Kind = std::string(kHabitBlocked);
    stop.Amount = 4;
    stop.Tags = {"defense"};
    for (i32 n = 0; n < 3; ++n)
        blocked.NoteHabit(stop);
    Check(HasId(blocked.TitleOffers(), "warden"), "three blocks earn Warden without the casts");

    Hero mended = StartHero(data);
    HabitNote skillHeal;
    skillHeal.Kind = std::string(kHabitHealed);
    skillHeal.Id = "second_wind";
    skillHeal.Amount = 8;
    skillHeal.Tags = {"heal"};
    HabitNote draught;
    draught.Kind = std::string(kHabitHealed);
    draught.Id = "minor_potion";
    draught.Amount = 8;
    draught.Tags = {"heal"};
    for (i32 n = 0; n < 3; ++n) {
        mended.NoteHabit(skillHeal);
        mended.NoteHabit(draught);
    }
    Check(HasId(mended.TitleOffers(), "mender"), "heals from a skill and a potion share one count");
    std::string why;
    const i32 will = mended.Attributes().Will;
    Check(mended.AcceptTitle("mender", why) && mended.EquipTitle("mender", why) &&
              mended.Attributes().Will == will + 1,
          "wearing Mender adds one will");

    Hero clean = StartHero(data);
    clean.NoteVictory(0, 20, 40, 3);
    Check(HasId(clean.TitleOffers(), "unscathed"), "a fight that dealt no damage earns Unscathed");
    Check(!HasId(clean.TitleOffers(), "brink"), "a win at half health is not a close one");
    Check(SystemCount(clean.System(), SystemEventKind::Mark, "", "gold") == 3,
          "the victory's gold is counted");
    Check(!HasId(clean.TitleOffers(), "runner"), "a win is not a flee");
    Hero left = StartHero(data);
    left.NoteFlee();
    left.NoteFlee();
    Check(!HasId(left.TitleOffers(), "runner"), "two retreats are short of Runner");
    left.NoteFlee();
    Check(HasId(left.TitleOffers(), "runner"), "the third retreat earns Runner");

    Hero brink = StartHero(data);
    if (brink.IsReady()) {
        const i32 stamina = brink.Attributes().Stamina;
        bool firstClose = false;
        for (i32 n = 0; n < 2; ++n) {
            Battle fight(data, std::make_unique<AgilityRoundModel>());
            Check(fight.Start("fighter", 1, "wolf", why), "a wolf fight can be taken to the brink");
            i32 strikes = 0;
            for (i32 step = 0; step < 40 && fight.Result() == BattleResult::Ongoing; ++step) {
                if (fight.Actor() == CombatantSide::Player) {
                    const i32 hp = fight.Player().Hp;
                    const i32 maxHp = fight.Player().MaxHp;
                    const bool low = hp > 0 && maxHp > 0 &&
                                     static_cast<i64>(hp) * 100 <=
                                         static_cast<i64>(maxHp) * data.GetSystem().ClutchPercent;
                    const ActionResult action =
                        (low || strikes < 2) ? fight.UseSkill("strike") : fight.Wait();
                    if (action.Accepted && action.SkillId == "strike")
                        ++strikes;
                    if (!action.Accepted) {
                        std::printf("    player action refused: %s\n", action.Text.c_str());
                        break;
                    }
                } else {
                    const ActionResult bite = fight.EnemyAct();
                    if (!bite.Accepted && fight.Result() == BattleResult::Ongoing) {
                        std::printf("    wolf action refused: %s\n", bite.Text.c_str());
                        break;
                    }
                }
            }
            const bool close = fight.Result() == BattleResult::Victory && fight.PlayerHurt() > 0 &&
                               fight.Player().Hp > 0 && fight.Player().MaxHp > 0 &&
                               static_cast<i64>(fight.Player().Hp) * 100 <=
                                   static_cast<i64>(fight.Player().MaxHp) *
                                       data.GetSystem().ClutchPercent;
            Check(close, "the wolf fight is won with almost nothing left");
            if (!close) {
                std::printf("    hp %d/%d hurt %d result %d\n", fight.Player().Hp,
                            fight.Player().MaxHp, fight.PlayerHurt(),
                            static_cast<int>(fight.Result()));
            }
            brink.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp,
                              fight.Gold());
            if (n == 0) {
                firstClose = close;
                Check(!HasId(brink.TitleOffers(), "brink"), "one close win is short of Brink");
            }
        }
        Check(firstClose && HasId(brink.TitleOffers(), "brink"),
              "the second close win earns Brink");
        Check(!HasId(brink.TitleOffers(), "unscathed"),
              "a close win took damage, so it is not clean");
        const std::vector<std::string> brinkNotice = brink.TakeNotices();
        Check(NoticeNames(brinkNotice, "Brink"), "the System names Brink");
        Check(brink.AcceptTitle("brink", why) && brink.EquipTitle("brink", why) &&
                  brink.Attributes().Stamina == stamina + 1,
              "wearing Brink adds one stamina");
    }

    Hero hexer = StartHero(data);
    if (hexer.IsReady()) {
        const i32 intellect = hexer.Attributes().Intellect;
        HabitNote exposed;
        exposed.Kind = std::string(kHabitStatus);
        exposed.Id = "exposed";
        exposed.Amount = 1;
        for (i32 n = 0; n < 6; ++n)
            hexer.NoteHabit(exposed);
        Check(!HasId(hexer.TitleOffers(), "hexer"),
              "a status that is not the curse does not earn Hexer");
        i32 curses = 0;
        for (i32 fightNo = 0; fightNo < 3 && curses < 4; ++fightNo) {
            Battle fight(data, std::make_unique<AgilityRoundModel>());
            Check(fight.Start("mage", 1, "wolf", why), "a mage can curse a wolf");
            for (i32 step = 0; step < 20 && fight.Result() == BattleResult::Ongoing && curses < 4;
                 ++step) {
                if (fight.Actor() != CombatantSide::Player) {
                    fight.EnemyAct();
                    continue;
                }
                const ActionResult cast = fight.UseSkill("hex");
                if (!cast.Accepted) {
                    std::printf("    hex refused: %s\n", cast.Text.c_str());
                    break;
                }
                for (const HabitNote& note : fight.Habits()) {
                    if (note.Kind != std::string(kHabitStatus) || note.Id != "hexed")
                        continue;
                    if (curses == 3)
                        Check(!HasId(hexer.TitleOffers(), "hexer"),
                              "three curses are short of Hexer");
                    hexer.NoteHabit(note);
                    ++curses;
                }
            }
        }
        Check(curses >= 4 && HasId(hexer.TitleOffers(), "hexer"),
              "four curses from the fight earn Hexer");
        if (curses < 4)
            std::printf("    curses %d\n", curses);
        const std::vector<std::string> hexerNotice = hexer.TakeNotices();
        Check(NoticeNames(hexerNotice, "Hexer"), "the System names Hexer");
        Check(hexer.AcceptTitle("hexer", why) && hexer.EquipTitle("hexer", why) &&
                  hexer.Attributes().Intellect == intellect + 1,
              "wearing Hexer adds one intellect");
        Check(!HasId(hexer.TitleOffers(), "brink"), "cursing a wolf is not a close win");
    }

    Hero host = StartHero(data);
    host.GrantXp(60);
    HabitNote mend;
    mend.Kind = std::string(kHabitHealed);
    mend.Amount = 10;
    HabitNote untouched;
    untouched.Kind = std::string(kHabitUntouched);
    untouched.Amount = 1;
    for (i32 n = 0; n < 4; ++n)
        host.NoteHabit(mend);
    host.NoteHabit(untouched);
    host.NoteHabit(untouched);
    const std::vector<std::string> paths = host.ChoiceIds();
    Check(HasId(paths, "oathbound"), "healed HP and untouched wins still open oathbound");
    Check(NoticeNames(host.TakeNotices(), "Oathbound"), "the System names the meld");
}

void TestLogSave()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    TempDir older("ascension-system-v7");
    Emerald::SaveData file;
    file.SetString("class", "fighter");
    file.SetInt("xp", 0);
    file.SetInt("counter.count", 1);
    file.SetString("counter.0.key", "skill.tag:crush");
    file.SetInt("counter.0.count", 6);
    file.SetInt("title.count", 1);
    file.SetString("title.0", "crusher");
    Emerald::SaveSystem version(older.Path, 7);
    Check(version.Save("run", file, "v7"), "a version 7 ledger writes");
    RunSave oldSaves(older.Path);
    const RunLoad old = oldSaves.Read();
    Check(static_cast<bool>(old) && old.FileVersion == 7 && old.Run.Career.System.NoticesSettled &&
              old.Run.Career.System.Log.empty(),
          "version 7 migrates with an empty log and a settled flag");
    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    std::string why;
    Check(hero.ImportCareer(old.Run.Career, why), "the version 7 ledger imports");
    Check(SystemCount(hero.System(), SystemEventKind::SkillUse, "", "crush") == 6,
          "the version 7 fixture keeps the crush skill count a real old save stored");
    Check(hero.OwnsTitle("crusher") && !HasId(hero.TitleOffers(), "crusher"),
          "a Crusher title already owned stays owned, and the old crush count does not offer it again");
    Check(!hero.System().NoticesSettled, "the settled flag is spent on the first evaluation");

    TempDir dir("ascension-system-log");
    RunSave saves(dir.Path);
    CareerRecord career;
    hero.ExportCareer(career);
    RunState run;
    run.Career = career;
    Check(saves.Write(run, why), "the log writes");
    const RunLoad again = saves.Read();
    Check(static_cast<bool>(again) && again.FileVersion == 9 &&
              std::find(again.Run.Career.System.Titles.begin(),
                        again.Run.Career.System.Titles.end(), "crusher") !=
                  again.Run.Career.System.Titles.end(),
          "version 9 keeps a Crusher title the old save already owned");
}

void TestMissingHurt()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    TempDir older("ascension-system-hurt");
    Emerald::SaveData file;
    file.SetString("class", "fighter");
    file.SetBool("fight.known", true);
    file.SetString("fight.actor", "player");
    file.SetInt("fight.order.count", 1);
    file.SetString("fight.order.0.side", "player");
    file.SetInt("fight.order.0.index", 0);
    file.SetInt("fight.order.0.agility", 5);
    file.SetInt("fight.foe.count", 1);
    file.SetString("fight.foe.0.id", "wolf");
    file.SetInt("fight.foe.0.hp", 10);
    file.SetString("fight.player.id", "fighter");
    file.SetInt("fight.player.hp", 20);
    Emerald::SaveSystem version(older.Path, 7);
    Check(version.Save("run", file, "v7"), "a version 7 mid-fight file writes");
    RunSave oldSaves(older.Path);
    const RunLoad old = oldSaves.Read();
    Check(static_cast<bool>(old) && old.FileVersion == 7 && old.Run.Fight.Known &&
              old.Run.Fight.PlayerHurt > 0,
          "a saved fight with no hurt key is already hurt");
    if (!old)
        return;
    Battle fight(data, std::make_unique<AgilityRoundModel>());
    std::string why;
    Check(fight.Start("fighter", 1, "wolf", why) && fight.ImportFight(old.Run.Fight, why) &&
              fight.PlayerHurt() > 0,
          "the restored fight keeps that hurt");
    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    hero.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp, 0);
    Check(!HasId(hero.TitleOffers(), "unscathed"),
          "a fight with no hurt key cannot count as untouched");

    file.SetInt("fight.hurt", 0);
    Check(version.Save("run", file, "v7"), "an explicit zero hurt writes");
    const RunLoad clean = oldSaves.Read();
    Check(static_cast<bool>(clean) && clean.Run.Fight.Known && clean.Run.Fight.PlayerHurt == 0,
          "a stored zero stays untouched");
}

void NoteHabitKind(Hero& hero, std::string_view kind, std::string_view id, i32 amount,
                   std::vector<std::string> tags = {})
{
    HabitNote note;
    note.Kind = std::string(kind);
    note.Id = std::string(id);
    note.Amount = amount;
    note.Tags = std::move(tags);
    hero.NoteHabit(note);
}

bool HabitsHave(const Battle& fight, std::string_view kind)
{
    for (const HabitNote& note : fight.Habits()) {
        if (note.Kind == kind)
            return true;
    }
    return false;
}

void TestEffectiveCounters()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    std::string why;

    Battle full(data, std::make_unique<AgilityRoundModel>());
    Check(full.Start("fighter", 1, "wolf", why), "a full-health fight starts");
    if (full.Actor() == CombatantSide::Enemy && full.Result() == BattleResult::Ongoing)
        full.EnemyAct();
    full.ClearHabits();
    full.SetPlayerHp(full.Player().MaxHp);
    if (full.Actor() == CombatantSide::Player && full.Result() == BattleResult::Ongoing) {
        const ActionResult wind = full.UseSkill("second_wind");
        Check(wind.Accepted && wind.Healing == 0 && !HabitsHave(full, kHabitHealed),
              "second wind at full health does not count as healing");
    } else {
        Check(false, "second wind at full health does not count as healing");
    }

    Battle potion(data, std::make_unique<AgilityRoundModel>());
    Check(potion.Start("fighter", 1, "wolf", why), "a potion fight starts");
    if (potion.Actor() == CombatantSide::Enemy && potion.Result() == BattleResult::Ongoing)
        potion.EnemyAct();
    potion.ClearHabits();
    potion.SetPlayerHp(potion.Player().MaxHp);
    const ItemDef* draught = data.FindItem("minor_potion");
    if (draught != nullptr && potion.Actor() == CombatantSide::Player &&
        potion.Result() == BattleResult::Ongoing) {
        const ActionResult drunk = potion.UseItem(*draught);
        Check(drunk.Accepted && drunk.Healing == 0 && !HabitsHave(potion, kHabitHealed),
              "a potion on a full-health hero does not count as healing");
    } else {
        Check(false, "a potion on a full-health hero does not count as healing");
    }

    Battle guard(data, std::make_unique<AgilityRoundModel>());
    Check(guard.Start("fighter", 1, "wolf", why), "a guard fight starts");
    if (guard.Actor() == CombatantSide::Enemy && guard.Result() == BattleResult::Ongoing)
        guard.EnemyAct();
    if (guard.Actor() == CombatantSide::Player && guard.Result() == BattleResult::Ongoing) {
        const ActionResult brace = guard.UseSkill("brace");
        Check(brace.Accepted && !HabitsHave(guard, kHabitBlocked),
              "raising a guard against nothing does not count as a block");
    }

    Battle curse(data, std::make_unique<AgilityRoundModel>());
    Check(curse.Start("fighter", 5, "barrow_brute", why), "a brute fight starts");
    bool stunned = false;
    for (i32 step = 0; step < 12 && curse.Result() == BattleResult::Ongoing; ++step) {
        if (curse.Actor() != CombatantSide::Player) {
            curse.EnemyAct();
            curse.ClearHabits();
            continue;
        }
        bool bellowed = false;
        for (const StatusInstance& status : curse.Enemy().Statuses) {
            if (status.Id == "steadfast")
                bellowed = true;
        }
        if (!bellowed) {
            curse.UseSkill("strike");
            curse.ClearHabits();
            continue;
        }
        const ActionResult blow = curse.UseSkill("heavy_blow");
        Check(blow.Accepted, "heavy blow is accepted against a steadfast brute");
        for (const HabitNote& note : curse.Habits()) {
            if (note.Kind == std::string(kHabitStatus) && note.Id == "stunned")
                stunned = true;
        }
        break;
    }
    Check(!stunned, "a stun shrugged off by steadfast does not count");

    Battle miss(data, std::make_unique<AgilityRoundModel>());
    Check(miss.Start("fighter", 1, "wolf", why), "a miss fight starts");
    if (miss.Actor() == CombatantSide::Enemy && miss.Result() == BattleResult::Ongoing) {
        miss.EnemyAct();
        Check(!HabitsHave(miss, kHabitDealt) && !HabitsHave(miss, kHabitFinisher),
              "an enemy turn does not count a player crush hit");
    }
}

void TestPathStyles()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;

    Hero defend = StartHero(data);
    if (!defend.IsReady())
        return;
    defend.GrantXp(60);
    for (i32 n = 0; n < 4; ++n)
        NoteHabitKind(defend, kHabitHealed, "second_wind", 10, {"heal"});
    NoteHabitKind(defend, kHabitDefensiveWin, {}, 1);
    NoteHabitKind(defend, kHabitDefensiveWin, {}, 1);
    Check(HasId(defend.ChoiceIds(), "oathbound") &&
              SystemCount(defend.System(), SystemEventKind::Mark, "", "clutch") == 0,
          "a defensive oathbound qualifies with zero clutch wins");

    Hero clean = StartHero(data);
    clean.GrantXp(60);
    for (i32 n = 0; n < 4; ++n)
        NoteHabitKind(clean, kHabitHealed, "second_wind", 10, {"heal"});
    NoteHabitKind(clean, kHabitUntouched, {}, 1);
    NoteHabitKind(clean, kHabitUntouched, {}, 1);
    Check(HasId(clean.ChoiceIds(), "oathbound"),
          "untouched wins can qualify oathbound without a clutch win");

    Hero close = StartHero(data);
    close.GrantXp(60);
    for (i32 n = 0; n < 4; ++n)
        NoteHabitKind(close, kHabitHealed, "second_wind", 10, {"heal"});
    NoteHabitKind(close, kHabitClutch, {}, 1);
    Check(HasId(close.ChoiceIds(), "oathbound"), "one clutch win can qualify oathbound");

    Hero healOnly = StartHero(data);
    healOnly.GrantXp(60);
    for (i32 n = 0; n < 8; ++n)
        NoteHabitKind(healOnly, kHabitHealed, "second_wind", 10, {"heal"});
    Check(!HasId(healOnly.ChoiceIds(), "oathbound"),
          "healing alone does not open oathbound");

    Hero crush = StartHero(data);
    crush.GrantXp(60);
    for (i32 n = 0; n < 4; ++n)
        NoteHabitKind(crush, kHabitDealt, "heavy_blow", 18, {"crush", "heavy"});
    Check(!HasId(crush.ChoiceIds(), "reaver"), "heavy crush hits without finishers stay closed");
    NoteHabitKind(crush, kHabitFinisher, "heavy_blow", 1, {"crush"});
    NoteHabitKind(crush, kHabitFinisher, "heavy_blow", 1, {"crush"});
    Check(HasId(crush.ChoiceIds(), "reaver"), "heavy crush hits and finishers open reaver");

    Hero light = StartHero(data);
    light.GrantXp(60);
    for (i32 n = 0; n < 8; ++n)
        NoteHabitKind(light, kHabitDealt, "heavy_blow", 8, {"crush"});
    NoteHabitKind(light, kHabitFinisher, "heavy_blow", 1, {"crush"});
    NoteHabitKind(light, kHabitFinisher, "heavy_blow", 1, {"crush"});
    Check(!HasId(light.ChoiceIds(), "reaver"), "light crush hits do not open reaver");

    Hero mage = StartHero(data);
    std::string why;
    Check(mage.AdoptStarter("mage", why), "a style mage starts");
    mage.GrantXp(60);
    NoteHexed(mage, 6);
    Check(!HasId(mage.ChoiceIds(), "hexbound"), "curses without afflicted wins stay closed");
    NoteAfflictedWins(mage, 2);
    Check(HasId(mage.ChoiceIds(), "hexbound"), "curses and afflicted wins open hexbound");

    const std::vector<std::string> first = crush.ChoiceIds();
    const std::vector<std::string> second = crush.ChoiceIds();
    Check(first == second && first.size() == 3 && first[0] == "berserker" && first[1] == "guardian" &&
              first[2] == "reaver",
          "the offer list is guaranteed paths, then the earned meld");
}

void TestObservedLines()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    const SystemRules& rules = data.GetSystem();
    Check(rules.ObservedHeader == "[System] Your actions have been observed.",
          "the observed header is the approved line");
    Check(rules.ObservedFooter == "Ascension available: {name}.",
          "the evolution footer is the approved line");
    Check(rules.ObservedMany == "Several paths have opened. The choice is yours alone.",
          "the several-paths line is the approved line");

    struct PathCase {
        const char* Starter;
        const char* Path;
        const char* Deed;
        const char* Fallback;
    };
    const PathCase paths[] = {
        {"fighter", "berserker",
         "You met strength with greater strength. Your fury left your foes no answer.",
         "There is a heat in you that has not yet been spent."},
        {"fighter", "guardian",
         "Blows meant to break you found nothing to break. You won by refusing to fall.",
         "You have learned where to stand. Others may one day stand behind you."},
        {"fighter", "oathbound",
         "Where others sought victory through strength alone, you endured. You restored what was "
         "lost and held your ground.",
         ""},
        {"fighter", "reaver", "Your heaviest blows landed true, and they ended what they began.", ""},
        {"mage", "elementalist",
         "Your fire found its mark again and again. The flame has begun to know your voice.",
         "A spark that is fed long enough will answer."},
        {"mage", "warlock",
         "You took power where it was offered and did not flinch at the price.",
         "Something beyond the veil has noticed your hunger."},
        {"mage", "hexbound", "Your curses held, and your enemies fell while still bearing them.", ""},
        {"rogue", "assassin",
         "You found the openings others missed, and the wounds you opened did not close.",
         "Patience and a blade are a dangerous pairing."},
        {"rogue", "scout", "You chose your quarry, marked it, and it did not escape you.",
         "Your eyes reach farther than your blade."},
        {"cleric", "priest",
         "Between the blows, you mended what was broken. Each time the fight would have kept you "
         "down, you rose.",
         "Your prayers have begun to carry weight."},
        {"cleric", "templar",
         "You raised your guard and struck back through it. Faith, for you, has an edge.",
         "You keep watch even when the line holds."},
    };

    for (const PathCase& row : paths) {
        const ClassDef* path = data.FindClass(row.Path);
        Check(path != nullptr && path->Observed == row.Deed, "the path keeps its approved deed line");
        if (path == nullptr)
            continue;
        if (path->Offer == EvolutionOffer::Guaranteed)
            Check(path->ObservedFallback == row.Fallback, "the path keeps its approved fallback");
        SystemState empty;
        Check(ObservedLine(empty, *path, row.Starter, 5) ==
                  (path->Offer == EvolutionOffer::Meld ? std::string(row.Deed)
                                                      : std::string(row.Fallback)),
              "an unmet observe deed shows the fallback, and a meld shows its deed line");
    }

    Hero fighter = StartHero(data);
    if (!fighter.IsReady())
        return;
    fighter.GrantXp(60);
    const ClassDef* berserker = data.FindClass("berserker");
    const ClassDef* guardian = data.FindClass("guardian");
    Check(berserker != nullptr &&
              ObservedLine(fighter.System(), *berserker, "fighter", 5) ==
                  berserker->ObservedFallback,
          "berserker shows the quiet line before the deed");
    for (i32 n = 0; n < 2; ++n)
        NoteHabitKind(fighter, kHabitAggressiveWin, {}, 1);
    Check(ObservedLine(fighter.System(), *berserker, "fighter", 5) == berserker->Observed,
          "berserker shows the deed line after aggressive wins");
    Check(guardian != nullptr &&
              ObservedLine(fighter.System(), *guardian, "fighter", 5) == guardian->ObservedFallback,
          "guardian shows the quiet line before the deed");
    NoteHabitKind(fighter, kHabitBlocked, "brace", 48, {"defense"});
    Check(ObservedLine(fighter.System(), *guardian, "fighter", 5) == guardian->Observed,
          "guardian shows the deed line after damage prevented");

    Hero mage = StartHero(data);
    std::string why;
    Check(mage.AdoptStarter("mage", why), "an observed mage starts");
    mage.GrantXp(60);
    const ClassDef* elementalist = data.FindClass("elementalist");
    const ClassDef* warlock = data.FindClass("warlock");
    Check(elementalist != nullptr &&
              ObservedLine(mage.System(), *elementalist, "mage", 5) == elementalist->ObservedFallback,
          "elementalist shows the quiet line before ember hits");
    for (i32 n = 0; n < 4; ++n)
        NoteHabitKind(mage, kHabitDealt, "ember", 8);
    Check(ObservedLine(mage.System(), *elementalist, "mage", 5) == elementalist->Observed,
          "elementalist shows the deed line after ember hits");
    Hero pact = StartHero(data);
    Check(pact.AdoptStarter("mage", why), "an observed warlock mage starts");
    pact.GrantXp(60);
    Check(warlock != nullptr &&
              ObservedLine(pact.System(), *warlock, "mage", 5) == warlock->ObservedFallback,
          "warlock shows the quiet line before hex and low-health casts have landed");
    for (i32 n = 0; n < 3; ++n)
        NoteHabitKind(pact, kHabitDealt, "hex", 6);
    Check(ObservedLine(pact.System(), *warlock, "mage", 5) == warlock->ObservedFallback,
          "hex alone does not show the warlock deed line");
    for (i32 n = 0; n < 3; ++n)
        NoteHabitKind(pact, kHabitCastLow, "hex", 1);
    Check(ObservedLine(pact.System(), *warlock, "mage", 5) == warlock->Observed,
          "warlock shows the deed line after landed hex and low-health casts");

    Hero rogue = StartHero(data);
    Check(rogue.AdoptStarter("rogue", why), "an observed rogue starts");
    rogue.GrantXp(60);
    const ClassDef* assassin = data.FindClass("assassin");
    const ClassDef* scout = data.FindClass("scout");
    for (i32 n = 0; n < 3; ++n)
        NoteHabitKind(rogue, kHabitDealt, "ambush", 8);
    Check(assassin != nullptr &&
              ObservedLine(rogue.System(), *assassin, "rogue", 5) == assassin->Observed,
          "assassin shows the deed line after ambush hits");
    for (i32 n = 0; n < 3; ++n)
        NoteHabitKind(rogue, kHabitDealt, "mark", 4);
    Check(scout != nullptr &&
              ObservedLine(rogue.System(), *scout, "rogue", 5) == scout->ObservedFallback,
          "scout stays quiet after mark hits that did not finish a marked foe");
    NoteHabitKind(rogue, kHabitStatus, "marked", 1);
    NoteHabitKind(rogue, kHabitStatus, "marked", 1);
    NoteHabitKind(rogue, kHabitMarkedKill, "wolf", 1);
    NoteHabitKind(rogue, kHabitMarkedKill, "wolf", 1);
    Check(scout != nullptr && ObservedLine(rogue.System(), *scout, "rogue", 5) == scout->Observed,
          "scout shows the deed line after marked foes fall");

    Hero cleric = StartHero(data);
    Check(cleric.AdoptStarter("cleric", why), "an observed cleric starts");
    cleric.GrantXp(60);
    const ClassDef* priest = data.FindClass("priest");
    const ClassDef* templar = data.FindClass("templar");
    Check(priest != nullptr &&
              ObservedLine(cleric.System(), *priest, "cleric", 5) == priest->ObservedFallback,
          "priest shows the quiet line before healing");
    NoteHabitKind(cleric, kHabitHealed, "prayer", 30, {"heal"});
    Check(ObservedLine(cleric.System(), *priest, "cleric", 5) == priest->Observed,
          "priest shows the deed line after HP restored");
    NoteHabitKind(cleric, kHabitBlocked, "sanctuary", 16, {"defense"});
    for (i32 n = 0; n < 3; ++n)
        NoteHabitKind(cleric, kHabitDealt, "smite", 8);
    Check(templar != nullptr &&
              ObservedLine(cleric.System(), *templar, "cleric", 5) == templar->Observed,
          "templar shows the deed line after ward and smite");

    Hero opened = StartHero(data);
    opened.GrantXp(60);
    const std::vector<std::string> notices = opened.TakeNotices();
    Check(NoticeNames(notices, "[System] Your actions have been observed.") &&
              NoticeNames(notices, "Ascension available: Berserker.") &&
              NoticeNames(notices, "Ascension available: Guardian.") &&
              NoticeNames(notices, "Several paths have opened. The choice is yours alone."),
          "several guaranteed paths announce the header, footers, and the closing line");
}

void FlushFight(Hero& hero, Battle& fight)
{
    for (const HabitNote& note : fight.Habits())
        hero.NoteHabit(note);
    fight.ClearHabits();
}

bool SameLedger(const SystemState& left, const SystemState& right)
{
    if (left.Counters.size() != right.Counters.size())
        return false;
    for (const SystemCounter& counter : left.Counters) {
        bool found = false;
        for (const SystemCounter& other : right.Counters) {
            if (other.Key == counter.Key && other.Count == counter.Count)
                found = true;
        }
        if (!found)
            return false;
    }
    return true;
}

bool PlayUntil(Hero& hero, Battle& fight, std::string_view skill, i32 limit)
{
    for (i32 step = 0; step < limit && fight.Result() == BattleResult::Ongoing; ++step) {
        if (fight.Actor() != CombatantSide::Player) {
            fight.EnemyAct();
            FlushFight(hero, fight);
            continue;
        }
        const ActionResult used = fight.UseSkill(skill);
        if (!used.Accepted)
            fight.Wait();
        FlushFight(hero, fight);
    }
    if (fight.Result() == BattleResult::Victory)
        hero.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp, fight.Gold());
    return fight.Result() == BattleResult::Victory;
}

void TestGuardBlock()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    Battle fight(data, std::make_unique<AgilityRoundModel>());
    std::string why;
    Check(fight.Start("fighter", 1, "wolf", why), "a wolf fight starts");
    if (fight.Result() == BattleResult::Ongoing && fight.Actor() == CombatantSide::Enemy) {
        fight.EnemyAct();
        fight.ClearHabits();
    }
    if (fight.Actor() != CombatantSide::Player || fight.Result() != BattleResult::Ongoing)
        return;
    const ActionResult brace = fight.UseSkill("brace");
    Check(brace.Accepted && fight.Habits().empty(), "raising a guard is not yet a block");
    if (fight.Actor() == CombatantSide::Enemy && fight.Result() == BattleResult::Ongoing)
        fight.EnemyAct();
    bool blocked = false;
    for (const HabitNote& note : fight.Habits()) {
        if (note.Kind == std::string(kHabitBlocked) && note.Amount > 0)
            blocked = true;
    }
    Check(blocked, "a guard that stops the next blow is a blocked habit");
}

void TestFightSnapshot()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    auto play = [&](Hero& hero, bool pause) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        std::string why;
        Check(fight.Start("fighter", 5, "wolf", why), "a snapshot fight starts");
        bool saved = false;
        for (i32 step = 0; step < 30 && fight.Result() == BattleResult::Ongoing; ++step) {
            if (fight.Actor() != CombatantSide::Player) {
                fight.EnemyAct();
                FlushFight(hero, fight);
                continue;
            }
            const ActionResult brace = fight.UseSkill("brace");
            Check(brace.Accepted, "the snapshot fight raises a guard");
            FlushFight(hero, fight);
            if (fight.Actor() == CombatantSide::Enemy && fight.Result() == BattleResult::Ongoing) {
                fight.EnemyAct();
                FlushFight(hero, fight);
            }
            if (pause && !saved && fight.Result() == BattleResult::Ongoing) {
                TempDir dir("ascension-fight-snapshot");
                RunSave saves(dir.Path);
                RunState run;
                hero.ExportCareer(run.Career);
                run.Fight = fight.ExportFight();
                run.Standing = RunStanding::Ongoing;
                Check(saves.Write(run, why), "the mid-fight snapshot writes");
                const RunLoad loaded = saves.Read();
                Check(static_cast<bool>(loaded) && loaded.Run.Fight.Known,
                      "the mid-fight snapshot reads");
                Battle resumed(data, std::make_unique<AgilityRoundModel>());
                Check(resumed.Start("fighter", 5, "wolf", why) &&
                          resumed.ImportFight(loaded.Run.Fight, why),
                      "the mid-fight snapshot restores");
                fight = std::move(resumed);
                saved = true;
            }
            if (fight.Result() != BattleResult::Ongoing)
                break;
            if (fight.Actor() == CombatantSide::Player) {
                fight.UseSkill("heavy_blow");
                FlushFight(hero, fight);
            }
        }
        if (fight.Result() == BattleResult::Victory)
            hero.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp,
                             fight.Gold());
        return fight.Result();
    };

    Hero straight = StartHero(data);
    Hero paused = StartHero(data);
    if (!straight.IsReady() || !paused.IsReady())
        return;
    straight.GrantXp(60);
    paused.GrantXp(60);
    const std::vector<std::string> straightOpen = straight.TakeNotices();
    const std::vector<std::string> pausedOpen = paused.TakeNotices();
    Check(!straightOpen.empty() && !pausedOpen.empty(), "the path notices are drained");
    Check(play(straight, false) == BattleResult::Victory, "the uninterrupted fight is won");
    Check(play(paused, true) == BattleResult::Victory, "the saved fight is won after the reload");
    Check(SameLedger(straight.System(), paused.System()),
          "a mid-fight save keeps the same ledger as the uninterrupted fight");
    Check(straight.ChoiceIds() == paused.ChoiceIds(),
          "a mid-fight save keeps the same evolution offers");
}

void TestHeavyCrushSplit()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    Hero hero = StartHero(data);
    if (!hero.IsReady())
        return;
    HabitNote light;
    light.Kind = std::string(kHabitDealt);
    light.Id = "heavy_blow";
    light.Amount = 8;
    light.Tags = {"crush"};
    hero.NoteHabit(light);
    HabitNote finish;
    finish.Kind = std::string(kHabitFinisher);
    finish.Id = "heavy_blow";
    finish.Amount = 1;
    finish.Tags = {"crush"};
    hero.NoteHabit(finish);
    Check(SystemCount(hero.System(), SystemEventKind::Mark, "", "heavy_crush") == 0,
          "a light crushing finisher does not increment heavy-crush");
    Check(SystemCount(hero.System(), SystemEventKind::Mark, "", "finisher") == 1,
          "the light crushing kill still counts as a finisher");

    Battle fight(data, std::make_unique<AgilityRoundModel>());
    std::string why;
    Check(fight.Start("fighter", 5, "wolf", why), "a light finisher fight starts");
    if (fight.Actor() == CombatantSide::Enemy && fight.Result() == BattleResult::Ongoing) {
        fight.EnemyAct();
        fight.ClearHabits();
    }
    fight.SetEnemyHp(1);
    if (fight.Actor() == CombatantSide::Player && fight.Result() == BattleResult::Ongoing) {
        const ActionResult blow = fight.UseSkill("strike");
        Check(blow.Accepted, "a light strike can finish a wounded wolf");
        bool heavyCrush = false;
        for (const HabitNote& note : fight.Habits()) {
            if (note.Kind != std::string(kHabitDealt))
                continue;
            for (const std::string& tag : note.Tags) {
                if (tag == "heavy")
                    heavyCrush = true;
            }
        }
        Check(!heavyCrush || blow.Damage * 100 >= 40 * data.GetSystem().HeavyPercent,
              "the finishing strike is judged by the damage it dealt");
    }
}

void TestAfflictedWins()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    std::string why;

    Battle fled(data, std::make_unique<AgilityRoundModel>());
    Check(fled.Start("mage", 5, "wolf", why), "a curse-and-flee fight starts");
    fled.SetFleeAllowed(true);
    for (i32 step = 0; step < 8 && fled.Result() == BattleResult::Ongoing; ++step) {
        if (fled.Actor() != CombatantSide::Player) {
            fled.EnemyAct();
            continue;
        }
        if (fled.Enemy().Hp == fled.Enemy().MaxHp)
            fled.UseSkill("hex");
        else
            break;
    }
    bool cursed = false;
    for (const StatusInstance& status : fled.Enemy().Statuses) {
        if (status.Id == "hexed")
            cursed = true;
    }
    const ActionResult left = fled.Flee();
    bool afflicted = false;
    for (const HabitNote& note : fled.Habits()) {
        if (note.Kind == std::string(kHabitAfflictedWin))
            afflicted = true;
    }
    Check(cursed && left.Accepted && fled.Result() == BattleResult::Fled && !afflicted,
          "a curse on a foe that survives a flee does not count as an afflicted win");

    Battle killed(data, std::make_unique<AgilityRoundModel>());
    Check(killed.Start("mage", 5, "wolf", why), "a curse-and-kill fight starts");
    Hero mage = StartHero(data);
    Check(mage.AdoptStarter("mage", why), "the curse mage starts");
    Check(PlayUntil(mage, killed, "hex", 24) , "the cursed wolf falls");
    Check(SystemCount(mage.System(), SystemEventKind::Mark, "", "afflicted_win") == 1,
          "one victory that kills a cursed foe counts one afflicted win");

    Battle pack(data, std::make_unique<AgilityRoundModel>());
    Check(pack.Start("mage", 8, "wolf_pack", why), "a pack fight starts");
    Hero packMage = StartHero(data);
    Check(packMage.AdoptStarter("mage", why), "the pack mage starts");
    for (i32 step = 0; step < 40 && pack.Result() == BattleResult::Ongoing; ++step) {
        if (pack.Actor() != CombatantSide::Player) {
            pack.EnemyAct();
            FlushFight(packMage, pack);
            continue;
        }
        i32 seat = -1;
        bool hexed = false;
        for (i32 index = 0; index < static_cast<i32>(pack.Enemies().size()); ++index) {
            const CombatantState& foe = pack.Enemies()[static_cast<usize>(index)];
            if (!foe.Alive())
                continue;
            seat = index;
            for (const StatusInstance& status : foe.Statuses) {
                if (status.Id == "hexed")
                    hexed = true;
            }
            break;
        }
        if (seat >= 0)
            pack.SetTarget(seat);
        pack.UseSkill(hexed ? "ember" : "hex");
        FlushFight(packMage, pack);
    }
    if (pack.Result() == BattleResult::Victory)
        packMage.NoteVictory(pack.PlayerHurt(), pack.Player().Hp, pack.Player().MaxHp, pack.Gold());
    Check(pack.Result() == BattleResult::Victory, "the cursed pack falls");
    Check(SystemCount(packMage.System(), SystemEventKind::Mark, "", "afflicted_win") == 1,
          "one victory counts one afflicted win however many cursed foes fell");
}

void WriteOldSave(const fs::path& dir, std::string_view klass, i32 xp,
                  std::string_view key, i32 count)
{
    Emerald::SaveData file;
    file.SetString("class", std::string(klass));
    file.SetInt("xp", xp);
    file.SetInt("counter.count", 1);
    file.SetString("counter.0.key", std::string(key));
    file.SetInt("counter.0.count", count);
    Emerald::SaveSystem version(dir, 8);
    Check(version.Save("run", file, "v8"), "a version 8 fixture writes");
}

void TestGrandfatherSaves()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    std::string why;

    TempDir eligible("ascension-grandfather-yes");
    WriteOldSave(eligible.Path, "fighter", 60, "tag:heal", 8);
    RunSave oldSaves(eligible.Path);
    const RunLoad old = oldSaves.Read();
    Check(static_cast<bool>(old) && old.FileVersion == 8, "the eligible 0.1.8 save migrates");
    Hero kept = StartHero(data);
    const std::vector<std::string> keptStart = kept.TakeNotices();
    Check(keptStart.empty(), "a fresh fighter has no System notices yet");
    Check(kept.ImportCareer(old.Run.Career, why), "the eligible career imports");
    const std::vector<std::string> firstLoad = kept.TakeNotices();
    const std::vector<std::string> expectedLoad = {
        "[System] Your actions have been observed.",
        "There is a heat in you that has not yet been spent.",
        "Ascension available: Berserker.",
        "You have learned where to stand. Others may one day stand behind you.",
        "Ascension available: Guardian.",
        "Where others sought victory through strength alone, you endured. You restored what was lost and held your ground.",
        "Ascension available: Oathbound.",
        "Several paths have opened. The choice is yours alone.",
    };
    Check(firstLoad == expectedLoad, "the first load announces the three open paths and nothing else");
    Check(HasId(kept.ChoiceIds(), "oathbound") &&
              SystemSum(kept.System(), SystemEventKind::Mark, "", "healed") == 0,
          "an eligible 0.1.8 fighter keeps Oathbound without invented healing");

    TempDir closed("ascension-grandfather-no");
    WriteOldSave(closed.Path, "fighter", 60, "tag:heal", 7);
    RunSave closedSaves(closed.Path);
    const RunLoad shut = closedSaves.Read();
    Hero denied = StartHero(data);
    Check(static_cast<bool>(shut) && denied.ImportCareer(shut.Run.Career, why),
          "the ineligible career imports");
    Check(!HasId(denied.ChoiceIds(), "oathbound"),
          "an ineligible 0.1.8 fighter does not gain Oathbound");

    CareerRecord again;
    kept.ExportCareer(again);
    TempDir round("ascension-grandfather-round");
    RunSave now(round.Path);
    RunState run;
    run.Career = again;
    Check(now.Write(run, why), "the migrated career writes");
    const RunLoad loaded = now.Read();
    Hero reloaded = StartHero(data);
    const std::vector<std::string> reloadStart = reloaded.TakeNotices();
    Check(reloadStart.empty(), "the reload hero starts with no notices");
    Check(static_cast<bool>(loaded) && reloaded.ImportCareer(loaded.Run.Career, why),
          "the migrated career reloads");
    Check(HasId(reloaded.ChoiceIds(), "oathbound") &&
              reloaded.System().Grandfathered.size() == 1 &&
              reloaded.System().Grandfathered[0] == "oathbound",
          "reload keeps the grandfathered offer once");
    const std::vector<std::string> reloadNotices = reloaded.TakeNotices();
    bool reloadOffer = false;
    for (const std::string& line : reloadNotices) {
        if (line.find("Ascension available:") != std::string::npos ||
            line.find("Path opened:") != std::string::npos ||
            line.find("[System] Your actions have been observed.") != std::string::npos)
            reloadOffer = true;
    }
    Check(!reloadOffer && reloadNotices.empty(),
          "reload fires zero offer notices");
    Check(reloaded.TitleOffers() == kept.TitleOffers() &&
              reloaded.SystemSkillOffers() == kept.SystemSkillOffers(),
          "reload does not duplicate titles or skills");

    TempDir reaverYes("ascension-grandfather-reaver");
    WriteOldSave(reaverYes.Path, "fighter", 60, "skill.tag:crush", 8);
    RunSave reaverSaves(reaverYes.Path);
    const RunLoad reaverOld = reaverSaves.Read();
    Hero reaverKept = StartHero(data);
    Check(static_cast<bool>(reaverOld) && reaverKept.ImportCareer(reaverOld.Run.Career, why),
          "the eligible reaver career imports");
    Check(HasId(reaverKept.ChoiceIds(), "reaver") &&
              SystemCount(reaverKept.System(), SystemEventKind::Mark, "", "heavy_crush") == 0,
          "an eligible 0.1.8 fighter keeps Reaver without invented crush hits");

    TempDir reaverNo("ascension-grandfather-reaver-no");
    WriteOldSave(reaverNo.Path, "fighter", 60, "skill.tag:crush", 7);
    RunSave reaverShut(reaverNo.Path);
    const RunLoad reaverClosed = reaverShut.Read();
    Hero reaverDenied = StartHero(data);
    Check(static_cast<bool>(reaverClosed) && reaverDenied.ImportCareer(reaverClosed.Run.Career, why),
          "the ineligible reaver career imports");
    Check(!HasId(reaverDenied.ChoiceIds(), "reaver"),
          "an ineligible 0.1.8 fighter does not gain Reaver");

    TempDir hexYes("ascension-grandfather-hex");
    WriteOldSave(hexYes.Path, "mage", 60, "mark:hexed", 8);
    RunSave hexSaves(hexYes.Path);
    const RunLoad hexOld = hexSaves.Read();
    Hero hexKept = StartHero(data);
    const std::vector<std::string> hexStart = hexKept.TakeNotices();
    Check(hexStart.empty(), "the hexbound hero starts with no notices");
    Check(static_cast<bool>(hexOld) && hexKept.ImportCareer(hexOld.Run.Career, why),
          "the eligible hexbound career imports");
    const std::vector<std::string> hexLoad = hexKept.TakeNotices();
    const std::vector<std::string> expectedHex = {
        "[System] Title earned: Hexer",
        "[System] Your actions have been observed.",
        "A spark that is fed long enough will answer.",
        "Ascension available: Elementalist.",
        "Something beyond the veil has noticed your hunger.",
        "Ascension available: Warlock.",
        "Your curses held, and your enemies fell while still bearing them.",
        "Ascension available: Hexbound.",
        "Several paths have opened. The choice is yours alone.",
    };
    Check(hexLoad == expectedHex,
          "the first hexbound load announces the three open paths and nothing else");
    Check(HasId(hexKept.ChoiceIds(), "hexbound") &&
              SystemCount(hexKept.System(), SystemEventKind::Mark, "", "afflicted_win") == 0,
          "an eligible 0.1.8 mage keeps Hexbound without invented afflicted wins");

    TempDir hexNo("ascension-grandfather-hex-no");
    WriteOldSave(hexNo.Path, "mage", 60, "mark:hexed", 7);
    RunSave hexShut(hexNo.Path);
    const RunLoad hexClosed = hexShut.Read();
    Hero hexDenied = StartHero(data);
    Check(static_cast<bool>(hexClosed) && hexDenied.ImportCareer(hexClosed.Run.Career, why),
          "the ineligible hexbound career imports");
    Check(!HasId(hexDenied.ChoiceIds(), "hexbound"),
          "an ineligible 0.1.8 mage does not gain Hexbound");

    CareerRecord hexAgain;
    hexKept.ExportCareer(hexAgain);
    TempDir hexRound("ascension-grandfather-hex-round");
    RunSave hexNow(hexRound.Path);
    RunState hexRun;
    hexRun.Career = hexAgain;
    Check(hexNow.Write(hexRun, why), "the migrated hexbound career writes");
    const RunLoad hexLoaded = hexNow.Read();
    Hero hexReloaded = StartHero(data);
    const std::vector<std::string> hexReloadStart = hexReloaded.TakeNotices();
    Check(hexReloadStart.empty(), "the hexbound reload hero starts with no notices");
    Check(static_cast<bool>(hexLoaded) && hexReloaded.ImportCareer(hexLoaded.Run.Career, why),
          "the migrated hexbound career reloads");
    Check(HasId(hexReloaded.ChoiceIds(), "hexbound") &&
              hexReloaded.System().Grandfathered.size() == 1 &&
              hexReloaded.System().Grandfathered[0] == "hexbound",
          "reload keeps the grandfathered Hexbound offer once");
    const std::vector<std::string> hexReload = hexReloaded.TakeNotices();
    bool hexReloadOffer = false;
    for (const std::string& line : hexReload) {
        if (line.find("Ascension available:") != std::string::npos ||
            line.find("Path opened:") != std::string::npos ||
            line.find("[System] Your actions have been observed.") != std::string::npos)
            hexReloadOffer = true;
    }
    Check(!hexReloadOffer && hexReload.empty(),
          "hexbound reload fires zero offer notices");
}

void TestSeededPaths()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    std::string why;
    const i32 seed = 1;
    Check(seed == 1, "the seeded path fights use seed 1");

    Hero oath = StartHero(data);
    if (!oath.IsReady())
        return;
    oath.GrantXp(60);
    const std::vector<std::string> oathOpen = oath.TakeNotices();
    Check(!oathOpen.empty(), "the oathbound notices are drained");
    for (i32 fightNo = 0; fightNo < 6; ++fightNo) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        fight.SetSeed(seed);
        Check(fight.Start("fighter", 5, "bandit", why), "an oathbound fight starts");
        for (i32 step = 0; step < 64 && fight.Result() == BattleResult::Ongoing; ++step) {
            if (fight.Actor() != CombatantSide::Player) {
                fight.EnemyAct();
                FlushFight(oath, fight);
                continue;
            }
            ActionResult used;
            if (fight.Player().Hp * 4 < fight.Player().MaxHp * 3)
                used = fight.UseSkill("second_wind");
            else if (fight.Player().GuardPercent <= 0)
                used = fight.UseSkill("brace");
            if (!used.Accepted)
                fight.UseSkill("strike");
            FlushFight(oath, fight);
        }
        Check(fight.Result() == BattleResult::Victory, "the oathbound script wins the fight");
        oath.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp, fight.Gold());
    }
    Check(SystemSum(oath.System(), SystemEventKind::Mark, "", "healed") >= 40,
          "the oathbound script restored the healed total");
    Check(SystemCount(oath.System(), SystemEventKind::Mark, "", "defensive_win") >= 2 &&
              SystemCount(oath.System(), SystemEventKind::Mark, "", "clutch") == 0,
          "the oathbound script earns defensive wins and no clutch win");
    Check(HasId(oath.ChoiceIds(), "oathbound"), "the oathbound script opens the meld");
    const ClassDef* oathPath = data.FindClass("oathbound");
    Check(oathPath != nullptr &&
              ObservedLine(oath.System(), *oathPath, "fighter", 5) == oathPath->Observed,
          "the oathbound script shows the approved observation");
    Check(NoticeNames(oath.TakeNotices(), "Oathbound"), "the System names Oathbound");

    Hero miss = StartHero(data);
    miss.GrantXp(60);
    Battle near(data, std::make_unique<AgilityRoundModel>());
    near.SetSeed(seed);
    Check(near.Start("fighter", 5, "wolf", why), "a near-miss fight starts");
    PlayUntil(miss, near, "second_wind", 8);
    Check(!HasId(miss.ChoiceIds(), "oathbound"), "near-miss healing does not open Oathbound");

    Hero reaver = StartHero(data);
    reaver.GrantXp(60);
    const std::vector<std::string> reaverOpen = reaver.TakeNotices();
    Check(!reaverOpen.empty(), "the reaver notices are drained");
    for (i32 fightNo = 0; fightNo < 8 && !HasId(reaver.ChoiceIds(), "reaver"); ++fightNo) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        fight.SetSeed(seed);
        Check(fight.Start("fighter", 5, "wolf", why), "a reaver fight starts");
        Check(PlayUntil(reaver, fight, "heavy_blow", 24), "the reaver script wins the fight");
    }
    Check(SystemCount(reaver.System(), SystemEventKind::Mark, "", "heavy_crush") >= 4 &&
              SystemCount(reaver.System(), SystemEventKind::Mark, "", "finisher") >= 2,
          "the reaver script lands heavy crush hits and finishers");
    Check(HasId(reaver.ChoiceIds(), "reaver"), "the reaver script opens the meld");
    const ClassDef* reaverPath = data.FindClass("reaver");
    Check(reaverPath != nullptr &&
              ObservedLine(reaver.System(), *reaverPath, "fighter", 5) == reaverPath->Observed,
          "the reaver script shows the approved observation");

    Hero hex = StartHero(data);
    Check(hex.AdoptStarter("mage", why), "a seeded mage starts");
    hex.GrantXp(60);
    const std::vector<std::string> hexOpen = hex.TakeNotices();
    Check(!hexOpen.empty(), "the hexbound notices are drained");
    for (i32 fightNo = 0; fightNo < 8 && !HasId(hex.ChoiceIds(), "hexbound"); ++fightNo) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        fight.SetSeed(seed);
        Check(fight.Start("mage", 5, "wolf", why), "a hexbound fight starts");
        Check(PlayUntil(hex, fight, "hex", 24), "the hexbound script wins the fight");
    }
    Check(SystemCount(hex.System(), SystemEventKind::Mark, "hexed", "") >= 6 &&
              SystemCount(hex.System(), SystemEventKind::Mark, "", "afflicted_win") >= 2,
          "the hexbound script lands curses and cursed victories");
    Check(HasId(hex.ChoiceIds(), "hexbound"), "the hexbound script opens the meld");
    const ClassDef* hexPath = data.FindClass("hexbound");
    Check(hexPath != nullptr &&
              ObservedLine(hex.System(), *hexPath, "mage", 5) == hexPath->Observed,
          "the hexbound script shows the approved observation");
}

bool ObserveSkillsHeld(const Database& data, const ClassDef& path, const DeedDef& deed)
{
    for (const DeedDef& part : deed.Parts) {
        if (!ObserveSkillsHeld(data, path, part))
            return false;
    }
    if (deed.Op != DeedOp::Count || deed.Id.empty() || deed.On != DeedOn::Mark)
        return true;
    if (data.FindSkill(deed.Id) == nullptr)
        return true;
    const ClassDef* base = data.FindClass(path.EvolvesFrom);
    if (base == nullptr)
        return false;
    for (const SkillGrant& grant : base->Skills) {
        if (grant.Id == deed.Id)
            return true;
    }
    return false;
}

void TestObserveReachable()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    for (const ClassDef& path : data.GetClasses()) {
        if (!path.IsEvolution() || path.Offer != EvolutionOffer::Guaranteed || !path.HasObserve)
            continue;
        Check(ObserveSkillsHeld(data, path, path.Observe),
              "a guaranteed observe deed names only skills the base class already has");
    }

    std::string why;
    Hero mage = StartHero(data);
    Check(mage.AdoptStarter("mage", why), "a level 4 mage starts");
    mage.GrantXp(40);
    Check(mage.Level() == 4, "forty experience is level 4");
    Battle fight(data, std::make_unique<AgilityRoundModel>());
    fight.SetSeed(1);
    Check(fight.Start("mage", 4, "wolf", why), "a low-health cast fight starts");
    if (fight.Actor() == CombatantSide::Enemy && fight.Result() == BattleResult::Ongoing) {
        fight.EnemyAct();
        FlushFight(mage, fight);
    }
    const ActionResult open = fight.UseSkill("hex");
    FlushFight(mage, fight);
    Check(open.Accepted && SystemCount(mage.System(), SystemEventKind::Mark, "", "cast_low") == 0,
          "a hex cast above half health does not count as a low cast");
    Battle ward(data, std::make_unique<AgilityRoundModel>());
    ward.SetSeed(1);
    Check(ward.Start("mage", 4, "bandit", why), "a low-health ward fight starts");
    if (ward.Actor() == CombatantSide::Enemy && ward.Result() == BattleResult::Ongoing) {
        ward.EnemyAct();
        FlushFight(mage, ward);
    }
    ward.SetPlayerHp(ward.Player().MaxHp / 2);
    const ActionResult aegis = ward.UseSkill("aegis");
    FlushFight(mage, ward);
    Check(aegis.Accepted && SystemCount(mage.System(), SystemEventKind::Mark, "", "cast_low") == 0,
          "a ward raised at low health does not count as a low cast");
    for (i32 cast = 0; cast < 3; ++cast) {
        Battle low(data, std::make_unique<AgilityRoundModel>());
        low.SetSeed(1);
        Check(low.Start("mage", 4, "bandit", why), "a low-health hex fight starts");
        if (low.Actor() == CombatantSide::Enemy && low.Result() == BattleResult::Ongoing) {
            low.EnemyAct();
            FlushFight(mage, low);
        }
        low.SetPlayerHp(low.Player().MaxHp / 2);
        const ActionResult hexed = low.UseSkill("hex");
        Check(hexed.Accepted, "a low-health hex is accepted");
        FlushFight(mage, low);
    }
    Check(SystemCount(mage.System(), SystemEventKind::Mark, "hex", "") >= 3 &&
              SystemCount(mage.System(), SystemEventKind::Mark, "", "cast_low") >= 3,
          "hex and low-health casts are reachable before level 5");
    mage.GrantXp(20);
    const ClassDef* warlock = data.FindClass("warlock");
    Check(warlock != nullptr && mage.Level() == 5 &&
              ObservedLine(mage.System(), *warlock, "mage", 5) == warlock->Observed,
          "the warlock deed line is reachable before level 5");
}

void TestStyleClassification()
{
    Database data = Shipped();
    if (!data.IsLoaded())
        return;
    std::string why;

    Hero plain = StartHero(data);
    if (!plain.IsReady())
        return;
    plain.GrantXp(60);
    for (i32 fightNo = 0; fightNo < 4; ++fightNo) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        fight.SetSeed(1);
        Check(fight.Start("fighter", 5, "wolf", why), "a plain strike fight starts");
        Check(PlayUntil(plain, fight, "strike", 24), "the plain strike fight is won");
    }
    const ClassDef* berserker = data.FindClass("berserker");
    Check(berserker != nullptr &&
              ObservedLine(plain.System(), *berserker, "fighter", 5) == berserker->ObservedFallback,
          "a plain Strike run does not show Berserker's deed line");
    Check(SystemCount(plain.System(), SystemEventKind::Mark, "", "aggressive_win") == 0,
          "plain Strikes do not count as aggressive wins");

    Hero brace = StartHero(data);
    brace.GrantXp(60);
    for (i32 fightNo = 0; fightNo < 4; ++fightNo) {
        Battle fight(data, std::make_unique<AgilityRoundModel>());
        fight.SetSeed(1);
        Check(fight.Start("fighter", 5, "wolf", why), "a one-brace fight starts");
        bool braced = false;
        for (i32 step = 0; step < 24 && fight.Result() == BattleResult::Ongoing; ++step) {
            if (fight.Actor() != CombatantSide::Player) {
                fight.EnemyAct();
                FlushFight(brace, fight);
                continue;
            }
            if (!braced) {
                fight.UseSkill("brace");
                braced = true;
            } else {
                fight.UseSkill("strike");
            }
            FlushFight(brace, fight);
        }
        if (fight.Result() == BattleResult::Victory)
            brace.NoteVictory(fight.PlayerHurt(), fight.Player().Hp, fight.Player().MaxHp,
                              fight.Gold());
        Check(fight.Result() == BattleResult::Victory, "the one-brace fight is won");
    }
    Check(SystemCount(brace.System(), SystemEventKind::Mark, "", "defensive_win") == 0,
          "one Brace per fight does not count as a defensive win");

    Hero cleaver = StartHero(data);
    Battle light(data, std::make_unique<AgilityRoundModel>());
    light.SetSeed(1);
    Check(light.Start("reaver", 5, "bandit", why), "a light cleave fight starts");
    if (light.Actor() == CombatantSide::Enemy && light.Result() == BattleResult::Ongoing) {
        light.EnemyAct();
        light.ClearHabits();
    }
    light.SetEnemyHp(8);
    const ActionResult swing = light.UseSkill("cleave");
    Check(swing.Accepted && light.Result() == BattleResult::Victory,
          "a light cleave can finish a wounded bandit");
    Check(swing.Damage * 100 < light.Enemy().MaxHp * data.GetSystem().HeavyCrushPercent,
          "the finishing cleave stayed under the crush heavy share");
    FlushFight(cleaver, light);
    Check(SystemCount(cleaver.System(), SystemEventKind::Mark, "", "heavy_crush") == 0 &&
              SystemSum(cleaver.System(), SystemEventKind::Mark, "", "heavy") == 0 &&
              !HasId(cleaver.TitleOffers(), "crusher"),
          "a light cleave kill does not raise heavy-crush, the heavy sum, or Crusher");
}

} // namespace

int main()
{
    TestBusDispatch();
    TestTitleThreshold();
    TestFreePoints();
    TestEvolutionOffers();
    TestCrushSkill();
    TestDeedRecovery();
    TestReaver();
    TestHexbound();
    TestTagDamage();
    TestSaveLedger();
    TestTitleSheet();
    TestTitleEquip();
    TestDeedCompounds();
    TestHabitCounts();
    TestModifierStack();
    TestDeedJson();
    TestPlaystyleTitles();
    TestLogSave();
    TestMissingHurt();
    TestGuardBlock();
    TestEffectiveCounters();
    TestPathStyles();
    TestObservedLines();
    TestFightSnapshot();
    TestHeavyCrushSplit();
    TestAfflictedWins();
    TestGrandfatherSaves();
    TestSeededPaths();
    TestStyleClassification();
    TestObserveReachable();
    if (g_Failures == 0)
        std::printf("All system checks passed.\n");
    else
        std::printf("%d system check(s) failed.\n", g_Failures);
    return g_Failures == 0 ? 0 : 1;
}
