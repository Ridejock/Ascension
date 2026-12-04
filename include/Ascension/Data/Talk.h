#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Ascension/Data/Types.h"
#include "Ascension/Progress/System.h"

namespace Ascension {

// A box line is wrapped to this many characters. A '/' in the data is a hard break
// before that wrap, and the slash is not part of the line.
inline constexpr i32 kTalkLineWidth = 40;

// One named list of ids a flag can read. The talk matches the list by name. It does
// not know that "found" is claimed drops.
struct TalkList {
    std::string_view Name;
    std::span<const std::string> Ids;
};

// Flags already set by the talk, and the named lists the run is offering.
struct TalkFacts {
    std::span<const std::string> Flags;
    std::span<const TalkList> Lists;
};

enum class TalkStep : u8 { Moved, Ended, Action };

struct TalkMove {
    TalkStep Step = TalkStep::Moved;
    std::string NodeId;
    std::string Action;
};

// Verbs a choice may name. shop_open opens the shop screen that already exists.
[[nodiscard]] bool KnownTalkAction(std::string_view action);

// True when the expression holds against the flags and lists in `facts`.
[[nodiscard]] bool FlagHolds(const FlagExpr& expr, const TalkFacts& facts);

// The first node whose requirements hold. Null when every node is gated off.
[[nodiscard]] const DialogueNode* TalkEntry(const DialogueDef& talk, const TalkFacts& facts);

// Choice indexes the player can pick, in file order. A choice's own requirements gate
// it. The node it names is reached when the choice is taken; that node's requirements
// are what pick the start, not what hides the choice.
void TalkVisible(const DialogueDef& talk, const DialogueNode& node, const TalkFacts& facts,
                 std::vector<i32>& indexes);

// Adds each id in `sets` that `flags` does not already hold.
void TalkApplySets(std::span<const std::string> sets, std::vector<std::string>& flags);

// `index` picks from the visible list. A negative index acknowledges a node that has
// no visible choices and ends the talk. False when the index does not fit.
[[nodiscard]] bool TalkChoose(const DialogueDef& talk, std::string& nodeId,
                              std::vector<std::string>& flags, const TalkFacts& facts, i32 index,
                              TalkMove& move);

// Splits `line` on '/' and wraps each piece to `width` characters.
void TalkBoxLines(std::string_view line, i32 width, std::vector<std::string>& out);

// The remark `sense` speaks for `facts`, or silence. `facts` is a query result
// (QueryTitles, or the fact FindTitleFact wrote). The first line whose condition
// holds wins. {title.name} and {title.description} are filled from that fact.
// An id that is not in `facts` does not match, and the id is never written into
// the line. A fact with an empty name cannot fill {title.name}.
struct TitleSenseMatch {
    bool Spoken = false;
    std::string Line;
    std::string TitleId;
};

// What this speaker may notice. SeesTitles opts in to a worn title
// (titleEquipped and anyTitleEquipped). NpcId is the dialogue id. A titleHeard
// line matches the flag heard.<npc>.<title> in Flags, and it still matches after
// the title is taken off. An empty NpcId matches no rumor.
struct TitleRemark {
    bool SeesTitles = false;
    std::string_view NpcId;
    std::span<const std::string> Flags;
};

// The talk flag a rumor writes for one equipped title. The npc id is the dialogue
// file's id. The title id is the catalog id. Neither is taken from a hard-coded list.
[[nodiscard]] std::string HeardFlag(std::string_view npcId, std::string_view titleId);

// True when `flags` already holds heard.<npc>.<title>.
[[nodiscard]] bool HeardFlagHeld(std::string_view npcId, std::string_view titleId,
                                 std::span<const std::string> flags);

// For each non-seer with hearsAfterSeconds at or below `townSeconds`, append
// heard.<npc>.<title> for every id in `equipped`. A speaker that omits the key,
// or that sees titles, is left alone. Flags already held are not added again.
void ApplyTownRumors(std::span<const DialogueDef> talks, std::span<const std::string> equipped,
                     f32 townSeconds, std::vector<std::string>& flags);

[[nodiscard]] TitleSenseMatch ResolveTitleSense(const TitleSense& sense,
                                                std::span<const TitleFact> facts,
                                                const TitleRemark& remark = {});
// `state` is the ledger. A when-deed can name a count, a class, or a title. The
// fact that fills {title.name} still comes from `facts`.
[[nodiscard]] TitleSenseMatch ResolveTitleSense(const TitleSense& sense,
                                                std::span<const TitleFact> facts,
                                                const SystemState& state, std::string_view classId,
                                                i32 level, const TitleRemark& remark = {});

class ArtPack;

// The label and portrait id the dialogue box draws for this speaker. Both come
// from that speaker's own file. Portrait is empty when the file sets none, and
// it is not filled from another speaker.
struct TalkSpeaker {
    std::string_view Label;
    std::string_view Portrait;
};

[[nodiscard]] TalkSpeaker TalkSpeakerOf(const DialogueDef& talk);

// The pack file for `speaker.Portrait`, or an empty path. Empty when this speaker
// has no portrait, the pack was not loaded, or the pack does not list that id.
// The lookup uses only that id.
[[nodiscard]] std::filesystem::path ResolveTalkPortrait(const TalkSpeaker& speaker,
                                                        const ArtPack& pack);

// Where the dialogue box puts its portrait and its type, in pixels from the
// panel's top-left. `frame` is the skinned panel's border, or 0 for the flat
// frame. Content is one panelPad inside that border, which is the interior
// padding the fight and the shop already keep. The label is centered in the
// line under that pad, so a font shorter than the line does not sit on the
// border. Body text follows the line by `lineGap`.
struct TalkBox {
    f32 ContentX = 0;
    f32 TextX = 0;
    f32 SlotY = 0;
    f32 LabelY = 0;
    f32 BodyY = 0;
    f32 Portrait = 0;
};

[[nodiscard]] TalkBox PlaceTalkBox(f32 panelPad, f32 lineGap, f32 rowGap, f32 lineH, f32 frame,
                                   bool portrait, f32 portraitSize, f32 textH);

} // namespace Ascension
