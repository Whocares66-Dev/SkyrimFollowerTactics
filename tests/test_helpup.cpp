// Help up: a follower raising one of the party from bleedout, within a step
// or two (core/HelpUp.h, core/Rule.h HelpUp). No Skyrim.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Build.h"
#include "core/Evaluator.h"
#include "core/HelpUp.h"
#include "core/Routes.h"
#include "core/Vocabulary.h"

#include <string>

using namespace ft;
using namespace ft::test;

namespace
{

constexpr ActorId kHelper = 0xA2C94, kJenassa = 0xE1BA9, kMage = 0x1A6A1;

// The helper, in a fight, rested, able to raise anyone within the default
// reach for 30 stamina; Jenassa down beside them.
Snapshot Fallen(float distance = 120.0f)
{
    Snapshot s = Healthy();
    s.self = kHelper;
    s.inCombat = true;
    s.stamina = {100.0f, 100.0f};
    s.helpUpReach = HelpUpStyle{}.reach;
    s.helpUpStaminaCost = 30.0f;
    s.allies.push_back({kJenassa, {0.0f, 100.0f}, distance});
    s.allies.back().traits.Set(StatusKind::BleedingOut);
    return s;
}

RuleSet HelpUpTheLowest(ActionKind kind = ActionKind::HelpUp)
{
    Rule r;
    r.subject = SubjectKind::Ally;
    r.predicate = PredicateKind::HealthLowest;
    r.actionTarget = ActionTargetKind::Ally;
    r.FirstAction().kind = kind;
    r.label = "help up";
    RuleSet rs;
    rs.rules.push_back(r);
    return rs;
}

Verdict Why(const Snapshot &s, ActionKind kind = ActionKind::HelpUp)
{
    EvalContext ctx;
    Trace trace;
    const auto d = Evaluate(HelpUpTheLowest(kind), s, ctx, &trace);
    return d.Fired() ? Verdict::Fired : trace.at(0);
}

constexpr HelpUpStyle kStyle{};

HelpUpSeen ByThem(float distance = 120.0f)
{
    HelpUpSeen seen;
    seen.distance = distance;
    return seen;
}

} // namespace

TEST_CASE("help up is a follower's action, aimed at one of the party who can bleed out", "[helpup]")
{
    const auto kind = ActionKind::HelpUp;
    REQUIRE(IsHelpUp(kind));
    REQUIRE_FALSE(IsGive(kind));
    REQUIRE(IsActionValidFor(ActionTargetKind::Ally, kind));
    REQUIRE(IsActionValidFor(ActionTargetKind::Follower, kind));
    // The player dies rather than bleeds out; oneself, an enemy, a corpse:
    // never.
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Player, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Self, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Enemy, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Attacker, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Corpse, kind));
    REQUIRE(RouteOf(kind, Performer::Follower) == Route::HelpUp);
    REQUIRE(RouteOf(kind, Performer::Player) == Route::None);
    const auto parsed = ActionFromWireName(WireName(kind));
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == kind);
}

TEST_CASE("one of the party down within a step or two is helped up", "[helpup]")
{
    REQUIRE(Why(Fallen()) == Verdict::Fired);
}

TEST_CASE("each reason a help up waits is its own", "[helpup]")
{
    SECTION("not down")
    {
        Snapshot s = Fallen();
        s.allies.back().traits.status = 0;
        REQUIRE(Why(s) == Verdict::NotDown);
        REQUIRE(std::string(Explain(Verdict::NotDown, ActionKind::HelpUp)) == "they are not down");
    }
    SECTION("raised once already this fight")
    {
        Snapshot s = Fallen();
        s.allies.back().helpedUp = true;
        REQUIRE(Why(s) == Verdict::HelpedThisFight);
    }
    SECTION("someone else is at them")
    {
        Snapshot s = Fallen();
        s.allies.back().helping = {kMage, 0.0f, false};
        REQUIRE(Why(s) == Verdict::Taken);
        // This follower's own attempt is no claim against them.
        s.allies.back().helping = {kHelper, 0.0f, false};
        REQUIRE(Why(s) == Verdict::Fired);
    }
    SECTION("a heal is being cast at them: it stands them up as well")
    {
        Snapshot s = Fallen();
        GiveClaim heal{kMage, 0.0f, false};
        heal.healing = true;
        s.allies.back().giving = heal;
        REQUIRE(Why(s) == Verdict::BeingHealed);
    }
    SECTION("resting after an attempt given up")
    {
        Snapshot s = Fallen();
        s.helpUpResting = true;
        REQUIRE(Why(s) == Verdict::HelpUpResting);
    }
    SECTION("further than a step or two: no running over")
    {
        Snapshot s = Fallen(HelpUpStyle{}.reach + 1.0f);
        REQUIRE(Why(s) == Verdict::OutOfReach);
        REQUIRE(std::string(Explain(Verdict::OutOfReach, ActionKind::HelpUp)) == "too far away to help them up");
    }
    SECTION("out of a fight, or the player: no reach at all")
    {
        Snapshot s = Fallen(10.0f);
        s.helpUpReach = 0.0f;
        REQUIRE(Why(s) == Verdict::OutOfReach);
    }
    SECTION("not the stamina for it")
    {
        Snapshot s = Fallen();
        s.stamina = {29.0f, 100.0f};
        REQUIRE(Why(s) == Verdict::TooTired);
        s.stamina = {30.0f, 100.0f};
        REQUIRE(Why(s) == Verdict::Fired);
    }
}

TEST_CASE("a raise needs a clear moment by them", "[helpup]")
{
    HelpUpState state = BeginHelpUp(10.0, kStyle);
    REQUIRE(state.deadline == 10.0 + kStyle.maxSeconds);

    REQUIRE(AdvanceHelpUp(state, ByThem(), 10.5, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 11.4, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 11.5, kStyle) == HelpUpEnd::Raised);
}

TEST_CASE("a knock or a step too far starts the moment again", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 1.2, kStyle) == HelpUpEnd::None);

    HelpUpSeen knocked = ByThem();
    knocked.helperKnocked = true;
    REQUIRE(AdvanceHelpUp(state, knocked, 1.3, kStyle) == HelpUpEnd::None);
    // 1.5 s from the knock, not from the start.
    REQUIRE(AdvanceHelpUp(state, ByThem(), 2.7, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 2.9, kStyle) == HelpUpEnd::Raised);

    HelpUpState pushed = BeginHelpUp(0.0, kStyle);
    REQUIRE(AdvanceHelpUp(pushed, ByThem(kStyle.reach + 50.0f), 1.0, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(pushed, ByThem(), 2.4, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(pushed, ByThem(), 2.5, kStyle) == HelpUpEnd::Raised);
}

TEST_CASE("an attempt never clear for long enough is given up in time, and rested after", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle);
    HelpUpSeen knocked = ByThem();
    knocked.helperKnocked = true;
    HelpUpEnd end = HelpUpEnd::None;
    // A knock every second: never 1.5 s clear. Half-second steps, counted
    // whole so the clock does not drift.
    int step = 0;
    for (; step <= 20 && end == HelpUpEnd::None; ++step)
        end = AdvanceHelpUp(state, step % 2 == 0 ? knocked : ByThem(), step * 0.5, kStyle);
    const double t = step * 0.5;
    REQUIRE(end == HelpUpEnd::Timeout);
    REQUIRE(t - 0.5 >= kStyle.maxSeconds);
    REQUIRE(t - 0.5 < kStyle.maxSeconds + 0.5);
    REQUIRE(RestsAfter(HelpUpEnd::Timeout));
}

TEST_CASE("an attempt with nothing left to do ends at once, without a rest", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle);

    HelpUpSeen up = ByThem();
    up.targetDown = false;
    REQUIRE(AdvanceHelpUp(state, up, 0.5, kStyle) == HelpUpEnd::AlreadyUp);

    HelpUpSeen gone = ByThem();
    gone.targetPresent = false;
    REQUIRE(AdvanceHelpUp(state, gone, 0.5, kStyle) == HelpUpEnd::TargetGone);

    HelpUpSeen helperDown = ByThem();
    helperDown.helperAble = false;
    REQUIRE(AdvanceHelpUp(state, helperDown, 0.5, kStyle) == HelpUpEnd::HelperDown);

    for (const auto end : {HelpUpEnd::Raised, HelpUpEnd::AlreadyUp, HelpUpEnd::TargetGone, HelpUpEnd::HelperDown,
                           HelpUpEnd::CombatOver, HelpUpEnd::Abandoned})
        REQUIRE_FALSE(RestsAfter(end));
    for (const auto end : {HelpUpEnd::None, HelpUpEnd::Raised, HelpUpEnd::AlreadyUp, HelpUpEnd::TargetGone,
                           HelpUpEnd::HelperDown, HelpUpEnd::Timeout, HelpUpEnd::CombatOver, HelpUpEnd::Abandoned})
        REQUIRE(std::string(ToString(end)) != "?");
}

TEST_CASE("a blink out of the fight does not end an attempt; the fight ending does", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle);
    HelpUpSeen out = ByThem(kStyle.reach + 50.0f);
    out.helperInCombat = false;
    REQUIRE(AdvanceHelpUp(state, out, 0.2, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, out, 1.0, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, out, 1.8, kStyle) == HelpUpEnd::CombatOver);
}

TEST_CASE("the one raised stands with 30% of their health, and at least the engine's threshold", "[helpup]")
{
    // The game's share: 15 % of 200 is 30; a NPC's own value wins.
    REQUIRE(BleedoutThreshold(false, 0.0f, 0.15f, 200.0f) == Catch::Approx(30.0));
    REQUIRE(BleedoutThreshold(true, 50.0f, 0.15f, 200.0f) == Catch::Approx(50.0));

    // From nothing to 30 % of 200: 60.
    REQUIRE(RaiseAmount(0.0f, 200.0f, 30.0f, 0.30f) == Catch::Approx(60.0));
    // Partway there: only the rest.
    REQUIRE(RaiseAmount(25.0f, 200.0f, 30.0f, 0.30f) == Catch::Approx(35.0));
    // There already: nothing, never a heal.
    REQUIRE(RaiseAmount(70.0f, 200.0f, 30.0f, 0.30f) == Catch::Approx(0.0));
    // A record's threshold above the share: a point over it, so they stand.
    REQUIRE(RaiseAmount(0.0f, 200.0f, 100.0f, 0.30f) == Catch::Approx(101.0));
    // Never past the top.
    REQUIRE(RaiseAmount(0.0f, 20.0f, 30.0f, 0.30f) == Catch::Approx(20.0));
    REQUIRE(RaiseAmount(0.0f, 0.0f, 30.0f, 0.30f) == Catch::Approx(0.0));
}

TEST_CASE("the help up tuning is held to its ranges", "[helpup]")
{
    HelpUpStyle wild;
    wild.reach = 5000.0f;
    wild.holdSeconds = -1.0;
    wild.staminaCost = 3.0f;
    wild.raiseHealth = -0.2f;
    const HelpUpStyle held = wild.Clamped();
    REQUIRE(held.reach == HelpUpStyle::kReachMax);
    REQUIRE(held.holdSeconds == HelpUpStyle::kHoldMin);
    REQUIRE(held.staminaCost == HelpUpStyle::kCostMax);
    REQUIRE(held.raiseHealth == HelpUpStyle::kRaiseMin);
    REQUIRE(HelpUpStyle{}.Clamped() == HelpUpStyle{});
}

TEST_CASE("run to help up is help up that goes over to them first", "[helpup]")
{
    const auto kind = ActionKind::RunToHelpUp;
    REQUIRE(IsHelpUp(kind));
    REQUIRE(RunsToHelp(kind));
    REQUIRE_FALSE(RunsToHelp(ActionKind::HelpUp));
    REQUIRE(IsActionValidFor(ActionTargetKind::Ally, kind));
    REQUIRE(IsActionValidFor(ActionTargetKind::Follower, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Player, kind));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Self, kind));
    REQUIRE(RouteOf(kind, Performer::Follower) == Route::HelpUp);
    REQUIRE(RouteOf(kind, Performer::Player) == Route::None);
    const auto parsed = ActionFromWireName(WireName(kind));
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == kind);
}

TEST_CASE("run to help up fires as far as the follower can be drawn; help up does not", "[helpup]")
{
    Snapshot s = Fallen(800.0f);
    s.helpUpRunReach = 1536.0f;
    REQUIRE(Why(s, ActionKind::RunToHelpUp) == Verdict::Fired);
    REQUIRE(Why(s, ActionKind::HelpUp) == Verdict::OutOfReach);

    // Beyond the walk's reach, or where no one can be drawn: it waits.
    Snapshot far = Fallen(1600.0f);
    far.helpUpRunReach = 1536.0f;
    REQUIRE(Why(far, ActionKind::RunToHelpUp) == Verdict::OutOfReach);
    Snapshot undrawn = Fallen(800.0f);
    undrawn.helpUpRunReach = 0.0f;
    REQUIRE(Why(undrawn, ActionKind::RunToHelpUp) == Verdict::OutOfReach);
    // Close by, it is help up as it stands.
    Snapshot near = Fallen(120.0f);
    REQUIRE(Why(near, ActionKind::RunToHelpUp) == Verdict::Fired);
}

TEST_CASE("running over, the moment by them begins on arrival", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle, 800.0f, true);
    REQUIRE(state.walking);
    // Closing in: still walking, whatever the moment's clock would say.
    REQUIRE(AdvanceHelpUp(state, ByThem(600.0f), 1.0, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(400.0f), 2.0, kStyle) == HelpUpEnd::None);
    REQUIRE(state.walking);
    // Within reach: the walk is over and the moment starts here.
    REQUIRE(AdvanceHelpUp(state, ByThem(150.0f), 3.0, kStyle) == HelpUpEnd::None);
    REQUIRE_FALSE(state.walking);
    REQUIRE(state.deadline == 3.0 + kStyle.maxSeconds);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 4.4, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 4.6, kStyle) == HelpUpEnd::Raised);
}

TEST_CASE("a run that gets no closer is given up, and rested after", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle, 800.0f, true);
    HelpUpEnd end = HelpUpEnd::None;
    int step = 0;
    for (; step <= 40 && end == HelpUpEnd::None; ++step)
        end = AdvanceHelpUp(state, ByThem(790.0f), step * 0.5, kStyle);
    const double t = step * 0.5;
    REQUIRE(end == HelpUpEnd::Unreached);
    REQUIRE(t - 0.5 <= kStallSeconds + 0.5);
    REQUIRE(RestsAfter(HelpUpEnd::Unreached));
    REQUIRE(std::string(ToString(HelpUpEnd::Unreached)) != "?");

    // The fallen up on the way: over at once, without a rest.
    HelpUpState up = BeginHelpUp(0.0, kStyle, 800.0f, true);
    HelpUpSeen stood = ByThem(600.0f);
    stood.targetDown = false;
    REQUIRE(AdvanceHelpUp(up, stood, 1.0, kStyle) == HelpUpEnd::AlreadyUp);
}

TEST_CASE("help up, or a run begun within reach, walks nowhere", "[helpup]")
{
    REQUIRE_FALSE(BeginHelpUp(0.0, kStyle, 800.0f, false).walking);
    REQUIRE_FALSE(BeginHelpUp(0.0, kStyle, 150.0f, true).walking);
}

TEST_CASE("what broke the moment is counted once per break", "[helpup]")
{
    HelpUpState state = BeginHelpUp(0.0, kStyle);
    HelpUpSeen knocked = ByThem();
    knocked.helperKnocked = true;
    // A knock lasting three ticks is one.
    REQUIRE(AdvanceHelpUp(state, knocked, 0.5, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, knocked, 1.0, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, knocked, 1.5, kStyle) == HelpUpEnd::None);
    REQUIRE(state.knocks == 1);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 2.0, kStyle) == HelpUpEnd::None);
    // Then a step out of reach, and another knock after a clear tick.
    REQUIRE(AdvanceHelpUp(state, ByThem(kStyle.reach + 10.0f), 2.5, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, ByThem(), 3.0, kStyle) == HelpUpEnd::None);
    REQUIRE(AdvanceHelpUp(state, knocked, 3.5, kStyle) == HelpUpEnd::None);
    REQUIRE(state.knocks == 2);
    REQUIRE(state.strays == 1);
}
