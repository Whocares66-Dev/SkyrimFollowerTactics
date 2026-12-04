#include "game/HelpUp.h"

#include "core/I18n.h"
#include "game/Approach.h"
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

using ft::i18n::TrFormat;

// How close the area holds the helper to the fallen while the moment
// lasts: well inside the reach, so fighting on within it does not take
// them out of it.
constexpr float kHoldRadius = 100.0f;

// After the one raised has been out of the fight this long, the fight they
// were raised in is over, and they may be raised once again in the next.
// A blink out of combat (a menu, between targets) is not the end of it.
constexpr double kFightOverAfter = 5.0;

struct Attempt
{
    RE::ActorHandle helper;
    RE::ActorHandle target;
    std::uint32_t helperId = 0;
    std::uint32_t targetId = 0;
    ft::HelpUpState state;
    float lastDistance = 0.0f;
    int ruleIndex = -1;
    std::string ruleName;
};

// Game thread, all of it.
std::vector<Attempt> g_attempts;

struct Rest
{
    std::uint32_t helperId = 0;
    double until = 0.0;
};
std::vector<Rest> g_rests;

// Those raised this fight, and since when they have been out of it (-1
// while in it).
struct Raised
{
    std::uint32_t targetId = 0;
    double outSince = -1.0;
};
std::vector<Raised> g_raised;

bool Down(RE::Actor *actor)
{
    return !actor || actor->IsDead() || (actor->AsActorState() && actor->AsActorState()->IsBleedingOut());
}

bool BleedingOut(RE::Actor *actor)
{
    return actor && actor->AsActorState() && actor->AsActorState()->IsBleedingOut();
}

float DistanceBetween(RE::Actor *a, RE::Actor *b)
{
    return a && b ? a->GetPosition().GetDistance(b->GetPosition()) : 0.0f;
}

// The look of it, still to come: a clip of the helper leaning down to the
// fallen, to play for the moment they hold (HelpUpStyle::holdSeconds) and
// stop when it ends. Called once each, at the start and at the end; they do
// nothing yet, so an attempt raises with no gesture at all.
void PresentHelpUpBegin([[maybe_unused]] RE::Actor *helper, [[maybe_unused]] RE::Actor *target)
{
}
void PresentHelpUpEnd([[maybe_unused]] RE::Actor *helper, [[maybe_unused]] bool raised)
{
}

// The health at which the engine stands `target` up: the record's own where
// it overrides it, else the game's share of their maximum (core's
// BleedoutThreshold, as 1.6.1170's 26389 has it).
// What the threshold was worked out from, kept for the log: it has read
// far below 15% of the bars' maximum in play (0.75 against ~450), and the
// inputs say why.
struct Threshold
{
    float value = 0.0f;
    float permanentHealth = 0.0f;
    float share = 0.0f;
    bool overridden = false;
    float own = 0.0f;
};

Threshold ThresholdOf(RE::Actor *target)
{
    Threshold t;
    auto *owner = target->AsActorValueOwner();
    t.permanentHealth = owner ? owner->GetPermanentActorValue(RE::ActorValue::kHealth) : 0.0f;
    const auto *base = target->GetActorBase();
    t.overridden = base && base->HasBleedoutOverride();
    t.own = base ? static_cast<float>(base->actorData.bleedoutOverride) : 0.0f;
    t.share = 0.15f; // Skyrim.esm's fBleedoutDefault, should the setting not be found
    if (auto *settings = RE::GameSettingCollection::GetSingleton())
        if (auto *setting = settings->GetSetting("fBleedoutDefault"))
            t.share = setting->GetFloat();
    t.value = ft::BleedoutThreshold(t.overridden, t.own, t.share, t.permanentHealth);
    return t;
}

struct Paid
{
    float health = 0.0f;
    float stamina = 0.0f;
    float maxHealth = 0.0f; // as the bars read it: what the 30% is of
    Threshold threshold;
};

// The raise: their health up to the share (at least over the threshold), by the
// damage modifier a Restore Health potion lands in -- what the engine's own
// bleedout check reads -- and the helper's stamina down by the cost.
Paid RaiseUp(RE::Actor *helper, RE::Actor *target, const ft::HelpUpStyle &style)
{
    Paid paid;
    paid.threshold = ThresholdOf(target);
    const ft::Stat health = ReadStat(target, RE::ActorValue::kHealth);
    paid.maxHealth = health.max;
    paid.health = ft::RaiseAmount(health.current, health.max, paid.threshold.value, style.raiseHealth);
    if (auto *owner = target->AsActorValueOwner(); owner && paid.health > 0.0f)
        owner->RestoreActorValue(RE::ActorValue::kHealth, paid.health);
    if (helper)
    {
        const ft::Stat stamina = ReadStat(helper, RE::ActorValue::kStamina);
        paid.stamina = (std::min)(stamina.current, style.staminaCost * stamina.max);
        if (auto *owner = helper->AsActorValueOwner(); owner && paid.stamina > 0.0f)
            owner->DamageActorValue(RE::ActorValue::kStamina, paid.stamina);
    }
    return paid;
}

void Report(const Attempt &attempt, RE::Actor *helper, ft::HelpUpEnd end, double now, const Paid &paid)
{
    std::vector<log::Field> fields;
    if (!helper)
        fields.emplace_back("followerId", log::Id(attempt.helperId));
    fields.emplace_back("ruleIndex", attempt.ruleIndex);
    fields.emplace_back("ruleName", attempt.ruleName);
    fields.emplace_back("kind", "help-up");
    fields.emplace_back("outcome", end == ft::HelpUpEnd::Raised ? "raised" : "not-raised");
    fields.emplace_back("reason", ft::ToString(end));
    fields.emplace_back("durationS", now - attempt.state.startedAt);
    fields.emplace_back("toFormId", log::Id(attempt.targetId));
    fields.emplace_back("endDistance", static_cast<double>(attempt.lastDistance));
    fields.emplace_back("knocks", attempt.state.knocks);
    fields.emplace_back("strays", attempt.state.strays);
    if (end == ft::HelpUpEnd::Raised)
    {
        fields.emplace_back("healthRestored", static_cast<double>(paid.health));
        fields.emplace_back("maxHealth", static_cast<double>(paid.maxHealth));
        fields.emplace_back("threshold", static_cast<double>(paid.threshold.value));
        fields.emplace_back("permanentHealth", static_cast<double>(paid.threshold.permanentHealth));
        fields.emplace_back("bleedoutShare", static_cast<double>(paid.threshold.share));
        fields.emplace_back("bleedoutOverride", paid.threshold.overridden);
        fields.emplace_back("bleedoutOwn", static_cast<double>(paid.threshold.own));
        fields.emplace_back("staminaPaid", static_cast<double>(paid.stamina));
    }
    log::actions.event(log::Level::Info, "rule.resolved", helper, fields,
                       "{} rule {} \"{}\": help up {:08X} in {:.2f} s -- {}{}; knocked {}, out of reach {}",
                       helper ? Describe(helper) : log::Id(attempt.helperId), attempt.ruleIndex, attempt.ruleName,
                       attempt.targetId, now - attempt.state.startedAt, ft::ToString(end),
                       end == ft::HelpUpEnd::Raised
                           ? fmt::format(" (+{:.0f} health of {:.0f}; threshold {:.1f} = {} of {:.0f} permanent; "
                                         "{:.0f} stamina)",
                                         paid.health, paid.maxHealth, paid.threshold.value,
                                         paid.threshold.overridden ? fmt::format("own {:.0f}", paid.threshold.own)
                                                                   : fmt::format("{:.2f}", paid.threshold.share),
                                         paid.threshold.permanentHealth, paid.stamina)
                           : std::string{},
                       attempt.state.knocks, attempt.state.strays);
}

// One step of one attempt: true when it is over.
bool Step(Attempt &attempt, double now)
{
    const auto helperPtr = attempt.helper.get();
    const auto targetPtr = attempt.target.get();
    RE::Actor *helper = helperPtr.get();
    RE::Actor *target = targetPtr.get();
    const ft::HelpUpStyle &style = CurrentHelpUpStyle();

    ft::HelpUpSeen seen;
    seen.helperAble = helper && !Down(helper) && helper->Is3DLoaded();
    seen.helperInCombat = helper && helper->IsInCombat();
    seen.helperKnocked = KnockedAbout(helper);
    seen.targetPresent = target && !target->IsDead() && target->Is3DLoaded();
    seen.targetDown = BleedingOut(target);
    seen.distance = DistanceBetween(helper, target);
    attempt.lastDistance = seen.distance;

    const ft::HelpUpEnd end = ft::AdvanceHelpUp(attempt.state, seen, now, style);
    if (end == ft::HelpUpEnd::None)
    {
        // Kept aimed: put back if anything turned it off.
        if (helper && target)
            DrawInCombat(helper, target, kHoldRadius);
        return false;
    }
    if (helper)
        ReleaseDraw(helper);
    Paid paid;
    if (end == ft::HelpUpEnd::Raised && target)
    {
        paid = RaiseUp(helper, target, style);
        g_raised.push_back({attempt.targetId, -1.0});
        if (helper)
            RE::SendHUDMessage::ShowHUDMessage(
                TrFormat("{} helps {} up", DisplayNameOf(helper), DisplayNameOf(target)).c_str());
    }
    if (ft::RestsAfter(end) && style.restSeconds > 0.0)
    {
        std::erase_if(g_rests, [&](const Rest &r) { return r.helperId == attempt.helperId; });
        g_rests.push_back({attempt.helperId, now + style.restSeconds});
    }
    PresentHelpUpEnd(helper, end == ft::HelpUpEnd::Raised);
    Report(attempt, helper, end, now, paid);
    return true;
}

} // namespace

const ft::HelpUpStyle &CurrentHelpUpStyle()
{
    static const ft::HelpUpStyle style = ft::HelpUpStyle{}.Clamped();
    return style;
}

ActionResult RequestHelpUp(RE::Actor *helper, RE::Actor *target, bool run, int ruleIndex, std::string_view ruleName)
{
    if (!helper || !target || helper == target)
        return ActionResult::NoTarget;
    if (IsHelpingUp(helper))
        return ActionResult::Busy;
    // Up again, or gone, since the rule fired.
    if (!BleedingOut(target) || target->IsDead())
        return ActionResult::NoTarget;
    Attempt attempt;
    attempt.helper = helper->GetHandle();
    attempt.target = target->GetHandle();
    attempt.helperId = helper->GetFormID();
    attempt.targetId = target->GetFormID();
    const double now = TacticsSeconds();
    attempt.lastDistance = DistanceBetween(helper, target);
    attempt.state =
        ft::BeginHelpUp(now, CurrentHelpUpStyle(), attempt.lastDistance, run, CurrentSettings().approach.maxSeconds);
    attempt.ruleIndex = ruleIndex;
    attempt.ruleName = ruleName;
    // Held by them while the moment lasts, and for Run to help up drawn
    // over to them first: the same area, centred on them and following
    // them. Without combat areas here a help up within reach goes on all
    // the same -- only a step too far restarts the moment -- but a run has
    // no way over.
    const bool held = DrawInCombat(helper, target, kHoldRadius);
    if (attempt.state.walking && !held)
        return ActionResult::CannotReach;
    log::actions.event(log::Level::Info, "help.begin", helper,
                       {{"toFormId", log::Id(attempt.targetId)},
                        {"toName", log::NameOf(target)},
                        {"distance", static_cast<double>(attempt.lastDistance)},
                        {"run", attempt.state.walking},
                        {"held", held}},
                       "{} {} {} up from {:.0f} away{}", Describe(helper),
                       attempt.state.walking ? "runs over to help" : "helps", Describe(target), attempt.lastDistance,
                       held ? "" : " (no area to hold them there)");
    PresentHelpUpBegin(helper, target);
    g_attempts.push_back(std::move(attempt));
    return ActionResult::Requested;
}

bool IsHelpingUp(const RE::Actor *actor)
{
    if (!actor)
        return false;
    const auto id = actor->GetFormID();
    return std::any_of(g_attempts.begin(), g_attempts.end(), [id](const Attempt &a) { return a.helperId == id; });
}

bool HelpUpResting(const RE::Actor *actor, double now)
{
    if (!actor)
        return false;
    const auto id = actor->GetFormID();
    return std::any_of(g_rests.begin(), g_rests.end(),
                       [id, now](const Rest &r) { return r.helperId == id && now < r.until; });
}

ft::GiveClaim HelpClaimOn(std::uint32_t targetId)
{
    ft::GiveClaim claim;
    for (const Attempt &a : g_attempts)
        if (a.targetId == targetId)
        {
            claim.by = a.helperId;
            claim.distance = a.lastDistance;
            break;
        }
    return claim;
}

bool RaisedThisFight(std::uint32_t targetId)
{
    return std::any_of(g_raised.begin(), g_raised.end(),
                       [targetId](const Raised &r) { return r.targetId == targetId; });
}

void TickHelpUps(double now)
{
    std::erase_if(g_rests, [now](const Rest &r) { return now >= r.until; });
    // Once a fight: forgotten when the one raised has been out of it a while.
    std::erase_if(g_raised, [now](Raised &r) {
        auto *actor = RE::TESForm::LookupByID<RE::Actor>(r.targetId);
        if (!actor || actor->IsDead())
            return true;
        if (actor->IsInCombat())
        {
            r.outSince = -1.0;
            return false;
        }
        if (r.outSince < 0.0)
            r.outSince = now;
        return now - r.outSince >= kFightOverAfter;
    });
    std::erase_if(g_attempts, [now](Attempt &a) { return Step(a, now); });
}

void EndAllHelpUps(const char *why)
{
    const double now = TacticsSeconds();
    for (const Attempt &attempt : g_attempts)
    {
        const auto helper = attempt.helper.get();
        if (helper)
            ReleaseDraw(helper.get());
        PresentHelpUpEnd(helper.get(), false);
        Report(attempt, helper.get(), ft::HelpUpEnd::Abandoned, now, Paid{});
    }
    if (!g_attempts.empty())
        log::actions.info("{} help up(s) let go: {}", g_attempts.size(), why);
    g_attempts.clear();
    g_rests.clear();
}

void ResetHelpUps()
{
    g_attempts.clear();
    g_rests.clear();
    g_raised.clear();
}

} // namespace ft::game
