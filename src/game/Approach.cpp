#include "game/Approach.h"

#include "core/Approach.h"
#include "core/Snapshot.h"
#include "game/Bag.h"
#include "game/CombatArea.h"
#include "game/Log.h"
#include "game/Sensors.h"
#include "game/Settings.h"
#include "game/Util.h"

#include <algorithm>
#include <string>
#include <vector>

namespace ft::game
{
namespace
{

// How close the area draws them: well inside the give reach, so the walk
// does not stop on its edge.
constexpr float kDrawRadius = 150.0f;

struct Walk
{
    RE::ActorHandle giver;
    RE::ActorHandle target;
    std::uint32_t giverId = 0;
    std::uint32_t targetId = 0;
    std::uint32_t potion = 0;
    ft::ApproachState state;
    float startDistance = 0.0f;
    float lastDistance = 0.0f;
    int ruleIndex = -1;
    std::string ruleName;
};

// Game thread.
std::vector<Walk> g_walks;

// A giver whose last walk was stuck or too slow, and until when they fight
// on instead of being drawn again (core/Approach.h, ApproachStyle): every
// walk for restSeconds (targetId 0), and walks to one they failed to reach
// `tries` times running for kApproachGiveUpSeconds.
struct Rest
{
    std::uint32_t giverId = 0;
    std::uint32_t targetId = 0;
    double until = 0.0;
};
std::vector<Rest> g_rests;

// Walks given up, by giver and the one they were for, since the last that
// arrived: what `tries` counts. Forgotten with the give-up it leads to, or
// after a fight's worth of quiet.
struct Failures
{
    std::uint32_t giverId = 0;
    std::uint32_t targetId = 0;
    int count = 0;
    double lastAt = 0.0;
};
std::vector<Failures> g_failures;
constexpr double kFailuresForgottenAfter = 60.0;

// A potion handed to one of the party a moment ago, by whom.
struct Given
{
    std::uint32_t giverId = 0;
    std::uint32_t targetId = 0;
    double at = 0.0;
};
std::vector<Given> g_given;

void Rested(std::uint32_t giverId, std::uint32_t targetId, double until)
{
    std::erase_if(g_rests, [&](const Rest &r) { return r.giverId == giverId && r.targetId == targetId; });
    g_rests.push_back({giverId, targetId, until});
}

// A walk that failed: a rest from every walk, and after `tries` in a row to
// the same one, a long rest from walking to them.
void Failed(const Walk &walk, double now, RE::Actor *giver)
{
    const ft::ApproachStyle style = CurrentSettings().approach;
    if (style.restSeconds > 0.0)
        Rested(walk.giverId, 0, now + style.restSeconds);
    auto it = std::find_if(g_failures.begin(), g_failures.end(),
                           [&](const Failures &f) { return f.giverId == walk.giverId && f.targetId == walk.targetId; });
    if (it == g_failures.end())
        it = g_failures.insert(g_failures.end(), Failures{walk.giverId, walk.targetId, 0, now});
    ++it->count;
    it->lastAt = now;
    if (it->count < style.tries)
        return;
    g_failures.erase(it);
    Rested(walk.giverId, walk.targetId, now + ft::kApproachGiveUpSeconds);
    log::actions.event(
        log::Level::Info, "give.approachGivenUp", giver,
        {{"toFormId", log::Id(walk.targetId)}, {"tries", style.tries}, {"forS", ft::kApproachGiveUpSeconds}},
        "{} gives up walking to {:08X} after {} tries; for {:.0f} s only by hand",
        giver ? Describe(giver) : log::Id(walk.giverId), walk.targetId, style.tries, ft::kApproachGiveUpSeconds);
}

void Arrived(const Walk &walk)
{
    std::erase_if(g_failures,
                  [&](const Failures &f) { return f.giverId == walk.giverId && f.targetId == walk.targetId; });
}

// Staggered, knocked down, getting up or ragdolled: the walk waits for them.
bool Knocked(RE::Actor *actor)
{
    if (!actor)
        return false;
    if (const auto *state = actor->AsActorState(); state && state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal)
        return true;
    if (actor->IsInRagdollState())
        return true;
    bool staggering = false;
    return actor->GetGraphVariableBool("IsStaggering", staggering) && staggering;
}

// Someone other than `giverId` gave to `targetId` within the moment.
bool GivenByAnother(std::uint32_t giverId, std::uint32_t targetId, double now)
{
    return std::any_of(g_given.begin(), g_given.end(), [&](const Given &g) {
        return g.targetId == targetId && g.giverId != giverId && now - g.at < ft::kJustGivenSeconds;
    });
}

float DistanceBetween(RE::Actor *a, RE::Actor *b)
{
    return a && b ? a->GetPosition().GetDistance(b->GetPosition()) : 0.0f;
}

bool Down(RE::Actor *actor)
{
    return !actor || actor->IsDead() || (actor->AsActorState() && actor->AsActorState()->IsBleedingOut());
}

void Report(const Walk &walk, RE::Actor *giver, ft::ApproachEnd end, ActionResult given, double now, float distance)
{
    std::vector<log::Field> fields;
    if (!giver)
        fields.emplace_back("followerId", log::Id(walk.giverId));
    fields.emplace_back("ruleIndex", walk.ruleIndex);
    fields.emplace_back("ruleName", walk.ruleName);
    fields.emplace_back("kind", "give-approach");
    fields.emplace_back("outcome", end != ft::ApproachEnd::Arrived    ? "not-given"
                                   : given == ActionResult::Performed ? "given"
                                   : given == ActionResult::Requested ? "handing-over"
                                                                      : "not-given");
    fields.emplace_back("reason", ft::ToString(end));
    fields.emplace_back("durationS", now - walk.state.startedAt);
    fields.emplace_back("startDistance", static_cast<double>(walk.startDistance));
    fields.emplace_back("endDistance", static_cast<double>(distance));
    fields.emplace_back("toFormId", log::Id(walk.targetId));
    fields.emplace_back("potionFormId", log::Id(walk.potion));
    log::actions.event(log::Level::Info, "rule.resolved", giver, fields,
                       "{} rule {} \"{}\": walked {:.0f} -> {:.0f} to {:08X} in {:.2f} s -- {}{}",
                       giver ? Describe(giver) : log::Id(walk.giverId), walk.ruleIndex, walk.ruleName,
                       walk.startDistance, distance, walk.targetId, now - walk.state.startedAt, ft::ToString(end),
                       end == ft::ApproachEnd::Arrived ? (given == ActionResult::Performed   ? ", given"
                                                          : given == ActionResult::Requested ? ", handing it over"
                                                                                             : ", NOT given")
                                                       : "");
}

// One step of one walk: true when it is over.
bool Step(Walk &walk, double now)
{
    const auto giverPtr = walk.giver.get();
    const auto targetPtr = walk.target.get();
    RE::Actor *giver = giverPtr.get();
    RE::Actor *target = targetPtr.get();

    ft::ApproachSeen seen;
    seen.giverAble = giver && !Down(giver) && giver->Is3DLoaded();
    seen.giverInCombat = giver && giver->IsInCombat();
    seen.giverKnocked = Knocked(giver);
    seen.givenByAnother = GivenByAnother(walk.giverId, walk.targetId, now);
    seen.targetPresent = target && !target->IsDead() && target->Is3DLoaded();
    seen.targetDown = target && target->AsActorState() && target->AsActorState()->IsBleedingOut();
    seen.distance = DistanceBetween(giver, target);
    auto *potion = RE::TESForm::LookupByID<RE::AlchemyItem>(walk.potion);
    // What this bottle does, not only health: a Restore Magicka or a
    // Fortify carried to someone unhurt is still worth the walk.
    if (target && potion)
        seen.notNeeded = !ft::PotionStillWanted(PotionNeedOn(potion, target));
    seen.potionCarried = giver && potion && CarriedOf(giver, potion).count > 0;

    const ft::ApproachEnd end = ft::AdvanceApproach(walk.state, seen, now, ft::Snapshot::kDefaultGiveReach);
    walk.lastDistance = seen.distance;
    if (end == ft::ApproachEnd::None)
    {
        // Kept aimed: the area follows the target by itself, and this puts
        // it back if anything turned it off.
        if (giver && target)
            DrawInCombat(giver, target, kDrawRadius);
        return false;
    }
    if (giver)
        ReleaseDraw(giver);
    if (ft::RestsAfter(end))
        Failed(walk, now, giver);
    // On arrival the bottle changes hands at once.
    ActionResult given = ActionResult::NoTarget;
    if (end == ft::ApproachEnd::Arrived)
    {
        given = HandOver(giver, walk.potion, walk.targetId);
        Arrived(walk);
    }
    Report(walk, giver, end, given, now, seen.distance);
    return true;
}

// Every walk to `targetId` but `giverId`'s ends: someone else saw to it.
void LetOthersGo(std::uint32_t giverId, std::uint32_t targetId, double now)
{
    std::erase_if(g_walks, [&](Walk &other) {
        if (other.targetId != targetId || other.giverId == giverId)
            return false;
        const auto otherGiver = other.giver.get();
        if (otherGiver)
        {
            ReleaseDraw(otherGiver.get());
        }
        Report(other, otherGiver.get(), ft::ApproachEnd::Superseded, ActionResult::NoTarget, now, other.lastDistance);
        return true;
    });
}

} // namespace

void NoteGiven(std::uint32_t giverId, std::uint32_t targetId)
{
    const double now = TacticsSeconds();
    std::erase_if(g_given, [&](const Given &g) { return g.targetId == targetId; });
    g_given.push_back({giverId, targetId, now});
}

ft::GiveClaim GiveClaimOn(std::uint32_t targetId, double now)
{
    ft::GiveClaim claim;
    for (const Given &g : g_given)
        if (g.targetId == targetId && now - g.at < ft::kJustGivenSeconds)
        {
            claim.by = g.giverId;
            claim.justGiven = true;
            return claim;
        }
    for (const Walk &walk : g_walks)
        if (walk.targetId == targetId)
        {
            claim.by = walk.giverId;
            claim.distance = walk.lastDistance;
            return claim;
        }
    return claim;
}

bool WalkGivenUp(const RE::Actor *giver, std::uint32_t targetId, double now)
{
    if (!giver)
        return false;
    const auto id = giver->GetFormID();
    return std::any_of(g_rests.begin(), g_rests.end(), [&](const Rest &r) {
        return r.giverId == id && r.targetId == targetId && targetId != 0 && now < r.until;
    });
}

ActionResult RequestApproach(RE::Actor *giver, std::uint32_t potionForm, RE::Actor *target, int ruleIndex,
                             std::string_view ruleName)
{
    if (!giver || !target)
        return ActionResult::NoTarget;
    if (IsApproaching(giver))
        return ActionResult::Busy;
    if (!DrawInCombat(giver, target, kDrawRadius))
        return ActionResult::CannotReach;
    Walk walk;
    walk.giver = giver->GetHandle();
    walk.target = target->GetHandle();
    walk.giverId = giver->GetFormID();
    walk.targetId = target->GetFormID();
    walk.potion = potionForm;
    walk.startDistance = DistanceBetween(giver, target);
    walk.lastDistance = walk.startDistance;
    const double now = TacticsSeconds();
    walk.state = ft::BeginApproach(now, walk.startDistance, CurrentSettings().approach.maxSeconds);
    // A nearer giver takes the walk over: the evaluator let this one fire
    // only if so (core/Approach.h, YieldsTo).
    LetOthersGo(walk.giverId, walk.targetId, now);
    walk.ruleIndex = ruleIndex;
    walk.ruleName = ruleName;
    log::actions.event(log::Level::Info, "give.approach", giver,
                       {{"toFormId", log::Id(walk.targetId)},
                        {"toName", log::NameOf(target)},
                        {"potionFormId", log::Id(potionForm)},
                        {"distance", static_cast<double>(walk.startDistance)},
                        {"allowedS", walk.state.deadline - walk.state.startedAt}},
                       "{} walks {:.0f} to {} to give a potion ({:.1f} s allowed)", Describe(giver), walk.startDistance,
                       Describe(target), walk.state.deadline - walk.state.startedAt);
    g_walks.push_back(std::move(walk));
    return ActionResult::Requested;
}

bool KnockedAbout(RE::Actor *actor)
{
    return Knocked(actor);
}

bool IsApproaching(const RE::Actor *actor)
{
    if (!actor)
        return false;
    const auto id = actor->GetFormID();
    return std::any_of(g_walks.begin(), g_walks.end(), [id](const Walk &w) { return w.giverId == id; });
}

bool ApproachResting(const RE::Actor *actor, double now)
{
    if (!actor)
        return false;
    const auto id = actor->GetFormID();
    return std::any_of(g_rests.begin(), g_rests.end(),
                       [id, now](const Rest &r) { return r.giverId == id && r.targetId == 0 && now < r.until; });
}

void TickApproaches(double now)
{
    std::erase_if(g_rests, [now](const Rest &r) { return now >= r.until; });
    std::erase_if(g_given, [now](const Given &g) { return now - g.at >= ft::kJustGivenSeconds; });
    std::erase_if(g_failures, [now](const Failures &f) { return now - f.lastAt >= kFailuresForgottenAfter; });
    std::erase_if(g_walks, [now](Walk &walk) { return Step(walk, now); });
}

void EndAllApproaches(const char *why)
{
    const double now = TacticsSeconds();
    for (const Walk &walk : g_walks)
    {
        const auto giver = walk.giver.get();
        if (giver)
            ReleaseDraw(giver.get());
        Report(walk, giver.get(), ft::ApproachEnd::Abandoned, ActionResult::NoTarget, now, 0.0f);
    }
    if (!g_walks.empty())
        log::actions.info("{} walk(s) to give let go: {}", g_walks.size(), why);
    g_walks.clear();
    g_rests.clear();
    g_given.clear();
    g_failures.clear();
}

void ResetApproaches()
{
    g_walks.clear();
    g_rests.clear();
    g_given.clear();
    g_failures.clear();
}

} // namespace ft::game
