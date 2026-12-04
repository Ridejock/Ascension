#include "Ascension/Data/Talk.h"

#include "Ascension/Data/ArtPack.h"

namespace Ascension {

namespace {

bool RequirementsHold(std::span<const FlagExpr> gates, const TalkFacts& facts)
{
    for (const FlagExpr& expr : gates) {
        if (!FlagHolds(expr, facts))
            return false;
    }
    return true;
}

bool ListHas(const TalkFacts& facts, std::string_view name, std::string_view id)
{
    for (const TalkList& list : facts.Lists) {
        if (list.Name != name)
            continue;
        for (const std::string& held : list.Ids) {
            if (held == id)
                return true;
        }
        return false;
    }
    return false;
}

bool HasToken(std::string_view line, std::string_view token)
{
    return line.find(token) != std::string_view::npos;
}

const TitleFact* FactWithId(std::span<const TitleFact> facts, std::string_view id)
{
    if (id.empty())
        return nullptr;
    for (const TitleFact& fact : facts) {
        if (fact.Id == id)
            return &fact;
    }
    return nullptr;
}

// The worn title in the earliest slot. An empty name is skipped when the line would
// have to print that name, because the id is not a name.
const TitleFact* ProminentWorn(std::span<const TitleFact> facts, bool needName)
{
    const TitleFact* best = nullptr;
    for (const TitleFact& fact : facts) {
        if (!fact.Equipped || fact.Slot < 0)
            continue;
        if (needName && fact.Name.empty())
            continue;
        if (best == nullptr || fact.Slot < best->Slot)
            best = &fact;
    }
    return best;
}

struct SensePick {
    bool Match = false;
    const TitleFact* Fact = nullptr;
};

SystemState FactsState(std::span<const TitleFact> facts)
{
    SystemState state;
    for (const TitleFact& fact : facts) {
        if (fact.Owned)
            state.Titles.push_back(fact.Id);
        if (fact.Equipped)
            state.Equipped.push_back(fact.Id);
    }
    return state;
}

DeedDef TitleDeed(TitleSenseWhen when, std::string_view id)
{
    DeedDef deed;
    deed.On = DeedOn::Title;
    deed.Id = std::string(id);
    deed.Worn = when == TitleSenseWhen::Equipped;
    return deed;
}

SensePick PickSenseLine(const TitleSenseLine& line, std::span<const TitleFact> facts,
                        const SystemState& state, std::string_view classId, i32 level,
                        const TitleRemark& remark)
{
    SensePick pick;
    const bool needsName = HasToken(line.Line, "{title.name}");
    const bool needsFact = needsName || HasToken(line.Line, "{title.");
    if (line.When == TitleSenseWhen::Fallback && !needsFact) {
        pick.Match = true;
        pick.Fact = ProminentWorn(facts, false);
        return pick;
    }
    const TitleFact* fact = nullptr;
    if (line.When == TitleSenseWhen::Equipped || line.When == TitleSenseWhen::Owned) {
        // A worn title is opt-in. An owned title is not sight, and stays available.
        if (line.When == TitleSenseWhen::Equipped && !remark.SeesTitles)
            return pick;
        if (!DeedHolds(state, classId, level, TitleDeed(line.When, line.TitleId)))
            return pick;
        fact = FactWithId(facts, line.TitleId);
        if (fact == nullptr)
            return pick;
        // A fact marked equipped with no slot is not being worn. The ledger's
        // equipped list has no such row; this is a query that never placed it.
        if (line.When == TitleSenseWhen::Equipped && fact->Slot < 0)
            return pick;
    } else if (line.When == TitleSenseWhen::Heard) {
        if (!HeardFlagHeld(remark.NpcId, line.TitleId, remark.Flags))
            return pick;
        fact = FactWithId(facts, line.TitleId);
        // The flag outlives the worn title. A line with no token does not need the fact.
        if (needsFact && fact == nullptr)
            return pick;
    } else if (line.When == TitleSenseWhen::Deed) {
        if (!DeedHolds(state, classId, level, line.WhenDeed))
            return pick;
        if (line.WhenDeed.Op == DeedOp::Count && line.WhenDeed.On == DeedOn::Title)
            fact = FactWithId(facts, line.WhenDeed.Id);
        else if (needsFact)
            fact = ProminentWorn(facts, needsName);
        if (needsFact && fact == nullptr)
            return pick;
    } else if (line.When == TitleSenseWhen::AnyEquipped) {
        if (!remark.SeesTitles)
            return pick;
        fact = ProminentWorn(facts, needsName);
        if (fact == nullptr)
            return pick;
    } else if (line.When == TitleSenseWhen::Fallback) {
        // A token names the worn title, so that fallback is sight and stays opt-in.
        if (needsFact && !remark.SeesTitles)
            return pick;
        fact = ProminentWorn(facts, needsName);
        if (fact == nullptr)
            return pick;
    } else {
        return pick;
    }
    if (needsName && (fact == nullptr || fact->Name.empty()))
        return pick;
    pick.Match = true;
    pick.Fact = fact;
    return pick;
}

// False when a brace is not {title.name} or {title.description}, or when {title.name}
// has nothing to print. The id is never copied in.
bool FillTitleLine(std::string_view pattern, const TitleFact* fact, std::string& out)
{
    out.clear();
    std::string_view rest = pattern;
    while (!rest.empty()) {
        const usize open = rest.find('{');
        if (open == std::string_view::npos) {
            out.append(rest);
            break;
        }
        out.append(rest.substr(0, open));
        rest.remove_prefix(open + 1);
        const usize close = rest.find('}');
        if (close == std::string_view::npos)
            return false;
        const std::string_view key = rest.substr(0, close);
        rest.remove_prefix(close + 1);
        if (key == "title.name") {
            if (fact == nullptr || fact->Name.empty())
                return false;
            out.append(fact->Name);
        } else if (key == "title.description") {
            if (fact == nullptr)
                return false;
            out.append(fact->Description);
        } else {
            return false;
        }
    }
    for (const char c : out) {
        if (c != ' ' && c != '/')
            return true;
    }
    return false;
}

void WrapPiece(std::string_view piece, i32 width, std::vector<std::string>& out)
{
    std::string_view rest = piece;
    while (!rest.empty()) {
        if (static_cast<i32>(rest.size()) <= width) {
            out.emplace_back(rest);
            return;
        }
        i32 split = width;
        for (i32 index = width; index > 0; --index) {
            if (rest[static_cast<usize>(index - 1)] == ' ') {
                split = index - 1;
                break;
            }
        }
        if (split <= 0)
            split = width;
        out.emplace_back(rest.substr(0, static_cast<usize>(split)));
        rest.remove_prefix(static_cast<usize>(split));
        while (!rest.empty() && rest.front() == ' ')
            rest.remove_prefix(1);
    }
}

} // namespace

bool KnownTalkAction(std::string_view action)
{
    return action == "shop_open";
}

bool FlagHolds(const FlagExpr& expr, const TalkFacts& facts)
{
    bool held = false;
    if (expr.Tail.empty()) {
        for (const std::string& flag : facts.Flags) {
            if (flag == expr.Head)
                held = true;
        }
    } else {
        held = ListHas(facts, expr.Head, expr.Tail);
    }
    if (expr.Negate)
        return !held;
    return held;
}

const DialogueNode* TalkEntry(const DialogueDef& talk, const TalkFacts& facts)
{
    for (const DialogueNode& node : talk.Nodes) {
        if (RequirementsHold(node.Requires, facts))
            return &node;
    }
    return nullptr;
}

void TalkVisible(const DialogueDef& talk, const DialogueNode& node, const TalkFacts& facts,
                 std::vector<i32>& indexes)
{
    indexes.clear();
    for (i32 index = 0; index < static_cast<i32>(node.Choices.size()); ++index) {
        const DialogueChoice& choice = node.Choices[static_cast<usize>(index)];
        if (!RequirementsHold(choice.Requires, facts))
            continue;
        if (choice.Kind == TalkChoiceKind::Next && talk.FindNode(choice.Next) == nullptr)
            continue;
        indexes.push_back(index);
    }
}

void TalkApplySets(std::span<const std::string> sets, std::vector<std::string>& flags)
{
    for (const std::string& id : sets) {
        bool have = false;
        for (const std::string& flag : flags) {
            if (flag == id)
                have = true;
        }
        if (!have)
            flags.push_back(id);
    }
}

bool TalkChoose(const DialogueDef& talk, std::string& nodeId, std::vector<std::string>& flags,
                const TalkFacts& facts, i32 index, TalkMove& move)
{
    const DialogueNode* node = talk.FindNode(nodeId);
    if (node == nullptr)
        return false;
    std::vector<i32> visible;
    TalkVisible(talk, *node, facts, visible);
    if (index < 0) {
        if (!visible.empty())
            return false;
        move = {};
        move.Step = TalkStep::Ended;
        return true;
    }
    if (index >= static_cast<i32>(visible.size()))
        return false;
    const usize choiceIndex = static_cast<usize>(visible[static_cast<usize>(index)]);
    const DialogueChoice& choice = node->Choices[choiceIndex];
    TalkApplySets(choice.Sets, flags);
    move = {};
    if (choice.Kind == TalkChoiceKind::End) {
        move.Step = TalkStep::Ended;
        return true;
    }
    if (choice.Kind == TalkChoiceKind::Action) {
        move.Step = TalkStep::Action;
        move.Action = choice.Action;
        return true;
    }
    const DialogueNode* next = talk.FindNode(choice.Next);
    if (next == nullptr)
        return false;
    TalkApplySets(next->Sets, flags);
    move.Step = TalkStep::Moved;
    move.NodeId = next->Id;
    nodeId = next->Id;
    return true;
}

TalkSpeaker TalkSpeakerOf(const DialogueDef& talk)
{
    TalkSpeaker speaker;
    speaker.Label = talk.Name;
    speaker.Portrait = talk.Portrait;
    return speaker;
}

std::filesystem::path ResolveTalkPortrait(const TalkSpeaker& speaker, const ArtPack& pack)
{
    if (speaker.Portrait.empty())
        return {};
    const ResolvedArt art = pack.Find(ArtSlot::NpcPortrait, speaker.Portrait);
    if (art.Origin != ArtOrigin::Pack || art.Picture.File.empty())
        return {};
    return art.Picture.File;
}

TalkBox PlaceTalkBox(f32 panelPad, f32 lineGap, f32 rowGap, f32 lineH, f32 frame, bool portrait,
                     f32 portraitSize, f32 textH)
{
    if (panelPad < 0.0f)
        panelPad = 0.0f;
    if (lineGap < 0.0f)
        lineGap = 0.0f;
    if (rowGap < 0.0f)
        rowGap = 0.0f;
    if (lineH < 0.0f)
        lineH = 0.0f;
    if (frame < 0.0f)
        frame = 0.0f;
    if (!portrait || portraitSize < 0.0f)
        portraitSize = 0.0f;
    if (textH < 0.0f)
        textH = 0.0f;
    if (textH > lineH)
        textH = lineH;

    // The border is drawn inside the panel edge. Measuring the pad from the
    // inner edge keeps that pad as open panel, on a flat frame and on a skin.
    const f32 inset = frame + panelPad;
    TalkBox box;
    box.ContentX = inset;
    box.Portrait = portrait ? portraitSize : 0.0f;
    box.TextX = inset;
    if (box.Portrait > 0.0f)
        box.TextX = inset + box.Portrait + rowGap;
    box.SlotY = inset;
    box.LabelY = inset + (lineH - textH) * 0.5f;
    box.BodyY = inset + lineH + lineGap;
    return box;
}

void TalkBoxLines(std::string_view line, i32 width, std::vector<std::string>& out)
{
    out.clear();
    if (width < 1)
        width = 1;
    std::string_view rest = line;
    while (true) {
        const usize slash = rest.find('/');
        std::string_view piece = slash == std::string_view::npos ? rest : rest.substr(0, slash);
        while (!piece.empty() && piece.front() == ' ')
            piece.remove_prefix(1);
        while (!piece.empty() && piece.back() == ' ')
            piece.remove_suffix(1);
        if (!piece.empty())
            WrapPiece(piece, width, out);
        if (slash == std::string_view::npos)
            return;
        rest.remove_prefix(slash + 1);
    }
}

std::string HeardFlag(std::string_view npcId, std::string_view titleId)
{
    std::string flag;
    flag.reserve(6 + npcId.size() + titleId.size() + 1);
    flag.append("heard.");
    flag.append(npcId);
    flag.push_back('.');
    flag.append(titleId);
    return flag;
}

bool HeardFlagHeld(std::string_view npcId, std::string_view titleId, std::span<const std::string> flags)
{
    if (npcId.empty() || titleId.empty())
        return false;
    const std::string flag = HeardFlag(npcId, titleId);
    for (const std::string& held : flags) {
        if (held == flag)
            return true;
    }
    return false;
}

void ApplyTownRumors(std::span<const DialogueDef> talks, std::span<const std::string> equipped,
                     f32 townSeconds, std::vector<std::string>& flags)
{
    if (!(townSeconds >= 0.0f))
        return;
    std::vector<std::string> gained;
    for (const DialogueDef& talk : talks) {
        if (!talk.HearsRumors() || townSeconds < talk.HearsAfterSeconds)
            continue;
        for (const std::string& titleId : equipped) {
            if (titleId.empty())
                continue;
            gained.push_back(HeardFlag(talk.Id, titleId));
        }
    }
    TalkApplySets(gained, flags);
}

TitleSenseMatch ResolveTitleSense(const TitleSense& sense, std::span<const TitleFact> facts,
                                    const SystemState& state, std::string_view classId, i32 level,
                                    const TitleRemark& remark)
{
    TitleSenseMatch match;
    for (const TitleSenseLine& line : sense.Lines) {
        const SensePick pick = PickSenseLine(line, facts, state, classId, level, remark);
        if (!pick.Match)
            continue;
        std::string spoken;
        if (!FillTitleLine(line.Line, pick.Fact, spoken))
            continue;
        match.Spoken = true;
        match.Line = std::move(spoken);
        if (pick.Fact != nullptr)
            match.TitleId = pick.Fact->Id;
        return match;
    }
    return match;
}

TitleSenseMatch ResolveTitleSense(const TitleSense& sense, std::span<const TitleFact> facts,
                                  const TitleRemark& remark)
{
    const SystemState state = FactsState(facts);
    return ResolveTitleSense(sense, facts, state, {}, 1, remark);
}

} // namespace Ascension
