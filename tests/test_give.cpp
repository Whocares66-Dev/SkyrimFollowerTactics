// Give: a potion out of the follower's bag to the player or another of the
// party, within reach (core/Rule.h, GiveStrongest). No Skyrim.

#include <catch2/catch_test_macros.hpp>

#include "Build.h"
#include "core/Editor.h"
#include "core/Evaluator.h"
#include "core/Routes.h"
#include "core/Vocabulary.h"

#include <string>

using namespace ft;
using namespace ft::test;

namespace
{

constexpr ActorId kLydia = 0xA2C8E;

Action Give(const char *effect, bool strongest = true)
{
    Action a;
    a.kind = strongest ? ActionKind::GiveStrongest : ActionKind::GiveWeakest;
    a.effect = effect;
    return a;
}

// IF the player's health is below <pct> THEN give them the strongest health
// potion.
Rule GivePlayerBelow(float pct)
{
    Rule r;
    r.subject = SubjectKind::Player;
    r.predicate = PredicateKind::HealthPctBelow;
    r.conditionArg = pct;
    r.actionTarget = ActionTargetKind::Player;
    r.FirstAction() = Give("Restore Health");
    r.label = "give";
    return r;
}

// The follower with three health potions of three strengths, and the player
// hurt, close by.
Snapshot Hurt(float playerHealth = 30.0f, float distance = 100.0f)
{
    Snapshot s = Healthy();
    s.potions.Add(0x101, 2, ConsumableKind::Potion, {"Restore Health", 25.0f, 0.0f});
    s.potions.Add(0x102, 1, ConsumableKind::Potion, {"Restore Health", 100.0f, 0.0f});
    ActorView &player = Player(s);
    player.health = {playerHealth, 100.0f};
    player.distance = distance;
    return s;
}

ActorView &Ally(Snapshot &s, ActorId id, float health, float distance)
{
    s.allies.push_back({id, {health, 100.0f}, distance});
    s.allies.back().magicka = s.allies.back().stamina = {100.0f, 100.0f};
    return s.allies.back();
}

} // namespace

TEST_CASE("give is a policy over potions, aimed only at the party", "[give]")
{
    for (const auto kind : {ActionKind::GiveStrongest, ActionKind::GiveWeakest, ActionKind::GivePotion})
    {
        INFO(WireName(kind));
        REQUIRE(IsGive(kind));
        // Not a consume: every question a consume asks of the follower is
        // asked of the one given to.
        REQUIRE_FALSE(IsConsume(kind));
        REQUIRE(ConsumableOf(kind) == ConsumableKind::Potion);
        REQUIRE(IsActionValidFor(ActionTargetKind::Player, kind));
        REQUIRE(IsActionValidFor(ActionTargetKind::Ally, kind));
        REQUIRE(IsActionValidFor(ActionTargetKind::Follower, kind));
        // Oneself is Drink; an enemy is never handed anything.
        REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Self, kind));
        REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Enemy, kind));
        REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Attacker, kind));
        REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Corpse, kind));
        // A follower hands one over; the player drinks their own.
        REQUIRE(RouteOf(kind, Performer::Follower) == Route::Give);
        REQUIRE(RouteOf(kind, Performer::Player) == Route::None);
        // Spaced as a potion drunk is.
        REQUIRE(MinimumCooldown(kind) == MinimumCooldown(ActionKind::DrinkStrongest));
        // The wire name reads back.
        const auto parsed = ActionFromWireName(WireName(kind));
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == kind);
    }
    REQUIRE(IsPolicy(ActionKind::GiveStrongest));
    REQUIRE(IsPolicy(ActionKind::GiveWeakest));
    REQUIRE(IsStrongest(ActionKind::GiveStrongest));
    REQUIRE_FALSE(IsStrongest(ActionKind::GiveWeakest));
    REQUIRE(NamesConsumable(ActionKind::GivePotion));
    REQUIRE(NamesForm(ActionKind::GivePotion));
    REQUIRE_FALSE(NamesForm(ActionKind::GiveStrongest));
    REQUIRE_FALSE(IsGive(ActionKind::DrinkStrongest));
}

TEST_CASE("a hurt player close by is handed the strongest health potion", "[give]")
{
    RuleSet rs;
    rs.rules.push_back(GivePlayerBelow(0.5f));
    EvalContext ctx;

    SECTION("fires at the player with the strongest bottle")
    {
        Snapshot s = Hurt();
        Trace trace;
        const auto d = Evaluate(rs, s, ctx, &trace);
        REQUIRE(d.Fired());
        REQUIRE(d.action() == ActionKind::GiveStrongest);
        REQUIRE(d.targetId() == kPlayerFormID);
        REQUIRE(d.actionForm() == 0x102);
    }

    SECTION("the weakest policy saves the strong one")
    {
        rs.rules[0].FirstAction() = Give("Restore Health", false);
        const auto d = Evaluate(rs, Hurt(), ctx);
        REQUIRE(d.Fired());
        REQUIRE(d.actionForm() == 0x101);
    }

    SECTION("not while the player is well")
    {
        Trace trace;
        const auto d = Evaluate(rs, Hurt(90.0f), ctx, &trace);
        REQUIRE_FALSE(d.Fired());
        REQUIRE(trace.at(0) == Verdict::ConditionFalse);
    }

    SECTION("too far to hand over: the rule waits and the one beneath gets its turn")
    {
        rs.rules.push_back(HealBelow(1.01f, "drink")); // always true: the follower drinks
        Snapshot s = Hurt(30.0f, Snapshot::kDefaultGiveReach + 1.0f);
        s.health = {50.0f, 100.0f};
        Trace trace;
        const auto d = Evaluate(rs, s, ctx, &trace);
        REQUIRE(trace.at(0) == Verdict::OutOfReach);
        REQUIRE(d.Fired());
        REQUIRE(d.ruleIndex == 1);
        REQUIRE(d.action() == ActionKind::DrinkStrongest);
        REQUIRE(std::string(Explain(Verdict::OutOfReach, ActionKind::GiveStrongest)) == "too far away to hand it over");
    }

    SECTION("the reach is the snapshot's to set")
    {
        Snapshot s = Hurt(30.0f, 400.0f);
        Trace trace;
        (void)Evaluate(rs, s, ctx, &trace);
        REQUIRE(trace.at(0) == Verdict::OutOfReach);
        s.giveReach = 500.0f;
        EvalContext fresh;
        REQUIRE(Evaluate(rs, s, fresh).Fired());
    }

    SECTION("nothing carried with the effect")
    {
        Snapshot s = Hurt();
        std::erase_if(s.potions.carried, [](const PotionStock::Carried &c) {
            return std::any_of(c.effects.begin(), c.effects.end(),
                               [](const PotionStock::Effect &e) { return e.name == "Restore Health"; });
        });
        Trace trace;
        const auto d = Evaluate(rs, s, ctx, &trace);
        REQUIRE_FALSE(d.Fired());
        REQUIRE(trace.at(0) == Verdict::NoResource);
        REQUIRE(std::string(Explain(Verdict::NoResource, ActionKind::GiveStrongest)) == "none in inventory");
    }

    SECTION("on cooldown for the player, not for another")
    {
        Snapshot s = Hurt();
        REQUIRE(Evaluate(rs, s, ctx).Fired());
        s.now += 1.0;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::ActionCooldown);

        // The same action at an ally is a different key.
        Rule ally;
        ally.subject = SubjectKind::Ally;
        ally.predicate = PredicateKind::HealthPctBelow;
        ally.conditionArg = 0.5f;
        ally.actionTarget = ActionTargetKind::Ally;
        ally.FirstAction() = Give("Restore Health");
        RuleSet both;
        both.rules.push_back(rs.rules[0]);
        both.rules.push_back(ally);
        Ally(s, kLydia, 20.0f, 150.0f);
        Player(s).health = {90.0f, 100.0f}; // the player no longer the lowest
        const auto d = Evaluate(both, s, ctx);
        REQUIRE(d.Fired());
        REQUIRE(d.targetId() == kLydia);
    }
}

TEST_CASE("an ally the condition matched is the one given to", "[give]")
{
    Snapshot s = Hurt(100.0f);
    Ally(s, 0x201, 80.0f, 120.0f);
    Ally(s, kLydia, 15.0f, 200.0f);

    Rule r;
    r.subject = SubjectKind::Ally;
    r.predicate = PredicateKind::HealthLowest;
    r.actionTarget = ActionTargetKind::Ally;
    r.FirstAction() = Give("Restore Health");
    RuleSet rs;
    rs.rules.push_back(r);
    EvalContext ctx;
    const auto d = Evaluate(rs, s, ctx);
    REQUIRE(d.Fired());
    REQUIRE(d.targetId() == kLydia);
    REQUIRE(d.actionForm() == 0x102);
}

TEST_CASE("no potion is given to one of the party who is bleeding out", "[give]")
{
    // Decided 2026-12-04: a bottle is for the hurt; the fallen are another
    // tactic's. Built into the action, since a rule's one condition cannot
    // say "hurt and not down".
    Snapshot s = Hurt(100.0f);
    Ally(s, kLydia, 5.0f, 100.0f).traits.Set(StatusKind::BleedingOut);

    Rule r;
    r.subject = SubjectKind::Ally;
    r.predicate = PredicateKind::HealthLowest;
    r.actionTarget = ActionTargetKind::Ally;
    r.FirstAction() = Give("Restore Health");
    RuleSet rs;
    rs.rules.push_back(r);
    EvalContext ctx;
    Trace trace;
    REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
    REQUIRE(trace.at(0) == Verdict::TargetDown);
    REQUIRE(std::string(Explain(Verdict::TargetDown, ActionKind::GiveStrongest)) ==
            "they are bleeding out: a potion is not for the fallen");

    // Up again: given as before.
    s.allies.back().traits.status = 0;
    EvalContext again;
    REQUIRE(Evaluate(rs, s, again).Fired());
}

TEST_CASE("a named follower is given to only while they are with the party", "[give]")
{
    Snapshot s = Hurt(100.0f);
    Rule r;
    r.subject = SubjectKind::Self;
    r.predicate = PredicateKind::Any;
    r.actionTarget = ActionTargetKind::Follower;
    r.actionTargetForm = kLydia;
    r.FirstAction() = Give("Restore Health");
    RuleSet rs;
    rs.rules.push_back(r);

    EvalContext ctx;
    Trace trace;
    REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
    REQUIRE(trace.at(0) == Verdict::NoTarget);

    Ally(s, kLydia, 40.0f, 90.0f);
    const auto d = Evaluate(rs, s, ctx);
    REQUIRE(d.Fired());
    REQUIRE(d.targetId() == kLydia);
}

TEST_CASE("a lasting potion is not handed to one who has it up already", "[give]")
{
    Snapshot s = Hurt(100.0f);
    s.potions.Add(0x301, 1, ConsumableKind::Potion, {"Resist Fire", 30.0f, 60.0f, true});
    Rule r;
    r.subject = SubjectKind::Player;
    r.predicate = PredicateKind::Any;
    r.actionTarget = ActionTargetKind::Player;
    r.FirstAction() = Give("Resist Fire");
    RuleSet rs;
    rs.rules.push_back(r);

    SECTION("up on the player: nothing to give")
    {
        Player(s).alchemy.push_back({"Resist Fire", 50.0f});
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::EffectActive);
    }

    SECTION("up on the follower only: the player still gets it")
    {
        s.potions.running.push_back({"Resist Fire", 50.0f});
        EvalContext ctx;
        const auto d = Evaluate(rs, s, ctx);
        REQUIRE(d.Fired());
        REQUIRE(d.actionForm() == 0x301);
    }

    SECTION("a weaker dose up: the stronger bottle is a gain")
    {
        Player(s).alchemy.push_back({"Resist Fire", 10.0f});
        EvalContext ctx;
        REQUIRE(Evaluate(rs, s, ctx).Fired());
    }

    SECTION("a named bottle is held against the same")
    {
        Action named;
        named.kind = ActionKind::GivePotion;
        named.form = 0x301;
        rs.rules[0].FirstAction() = named;
        Player(s).alchemy.push_back({"Resist Fire", 50.0f});
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::EffectActive);
    }
}

TEST_CASE("a named potion is given while one is carried", "[give]")
{
    Snapshot s = Hurt();
    Rule r = GivePlayerBelow(0.5f);
    Action named;
    named.kind = ActionKind::GivePotion;
    named.form = 0x101;
    r.FirstAction() = named;
    RuleSet rs;
    rs.rules.push_back(r);

    EvalContext ctx;
    const auto d = Evaluate(rs, s, ctx);
    REQUIRE(d.Fired());
    REQUIRE(d.actionForm() == 0x101);
    REQUIRE(d.targetId() == kPlayerFormID);

    std::erase_if(s.potions.carried, [](const PotionStock::Carried &c) { return c.form == 0x101; });
    EvalContext fresh;
    Trace trace;
    REQUIRE_FALSE(Evaluate(rs, s, fresh, &trace).Fired());
    REQUIRE(trace.at(0) == Verdict::NoResource);
}

TEST_CASE("the editor reads a give rule as had when a bottle carries the effect", "[give]")
{
    Holdings has;
    Holdings::Consumable potion;
    potion.form = 0x102;
    potion.kind = ConsumableKind::Potion;
    potion.effects = {"Restore Health"};
    has.consumables.push_back(potion);

    Action a = Give("Restore Health");
    REQUIRE(ActionHad(a, has));
    a.effect = "Resist Fire";
    REQUIRE_FALSE(ActionHad(a, has));
}

TEST_CASE("further than a hand's reach, a give fires when the giver may walk over", "[give][approach]")
{
    RuleSet rs;
    rs.rules.push_back(GivePlayerBelow(0.5f));

    SECTION("no approach to be had: it waits, as it always did")
    {
        Snapshot s = Hurt(30.0f, 800.0f);
        REQUIRE(s.approachReach == 0.0f);
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::OutOfReach);
    }

    SECTION("within the approach reach: it fires at them, with the bottle chosen")
    {
        Snapshot s = Hurt(30.0f, 800.0f);
        s.approachReach = Snapshot::kDefaultApproachReach;
        EvalContext ctx;
        const auto d = Evaluate(rs, s, ctx);
        REQUIRE(d.Fired());
        REQUIRE(d.targetId() == kPlayerFormID);
        REQUIRE(d.actionForm() == 0x102);
    }

    SECTION("beyond the approach reach: too far all the same")
    {
        Snapshot s = Hurt(30.0f, Snapshot::kDefaultApproachReach + 1.0f);
        s.approachReach = Snapshot::kDefaultApproachReach;
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::OutOfReach);
    }

    SECTION("an approach reach shorter than the give reach changes nothing")
    {
        Snapshot s = Hurt(30.0f, 200.0f);
        s.approachReach = 100.0f;
        EvalContext ctx;
        REQUIRE(Evaluate(rs, s, ctx).Fired());
    }
    SECTION("given up walking to them: only by hand, for a while")
    {
        Snapshot s = Hurt(30.0f, 800.0f);
        s.approachReach = Snapshot::kDefaultApproachReach;
        Player(s).noWalk = true;
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::OutOfReach);
        Player(s).distance = 200.0f;
        REQUIRE(Evaluate(rs, s, ctx).Fired());
    }
}

TEST_CASE("a give to someone another giver is seeing to is left to them", "[give]")
{
    RuleSet rs;
    rs.rules.push_back(GivePlayerBelow(0.5f));
    constexpr ActorId kJenassa = 0xE1BA9;

    SECTION("another walking to them, not much further: taken, and the next rule is tried")
    {
        Snapshot s = Hurt(30.0f, 700.0f);
        s.approachReach = Snapshot::kDefaultApproachReach;
        Player(s).giving = {kJenassa, 800.0f, false};
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::Taken);
        REQUIRE(std::string(Explain(Verdict::Taken, ActionKind::GiveStrongest)) == "someone else is seeing to them");
    }

    SECTION("a good deal nearer: this follower takes it over")
    {
        Snapshot s = Hurt(30.0f, 300.0f);
        s.approachReach = Snapshot::kDefaultApproachReach;
        Player(s).giving = {kJenassa, 900.0f, false};
        EvalContext ctx;
        REQUIRE(Evaluate(rs, s, ctx).Fired());
    }

    SECTION("one just given: no second bottle, even at arm's length")
    {
        Snapshot s = Hurt(30.0f, 100.0f);
        Player(s).giving = {kJenassa, 0.0f, true};
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::Taken);
    }

    SECTION("someone casting a heal at them: no bottle, even from right beside them, and it says why")
    {
        Snapshot s = Hurt(30.0f, 100.0f);
        GiveClaim healer{kJenassa, 0.0f, false};
        healer.healing = true;
        Player(s).giving = healer;
        EvalContext ctx;
        Trace trace;
        REQUIRE_FALSE(Evaluate(rs, s, ctx, &trace).Fired());
        REQUIRE(trace.at(0) == Verdict::BeingHealed);
        REQUIRE(std::string(Explain(Verdict::BeingHealed, ActionKind::GiveStrongest)) ==
                "someone is casting a heal at them");
    }

    SECTION("the heal being cast is this follower's own: the bottle can still go")
    {
        Snapshot s = Hurt(30.0f, 100.0f);
        s.self = 0xA2C94;
        GiveClaim own{s.self, 0.0f, false};
        own.healing = true;
        Player(s).giving = own;
        EvalContext ctx;
        REQUIRE(Evaluate(rs, s, ctx).Fired());
    }

    SECTION("a rule beneath still gets its turn")
    {
        RuleSet two = rs;
        two.rules.push_back(HealBelow(1.01f, "drink")); // always true: the follower drinks
        Snapshot s = Hurt(30.0f, 100.0f);
        s.health = {50.0f, 100.0f};
        Player(s).giving = {kJenassa, 0.0f, true};
        EvalContext ctx;
        const auto d = Evaluate(two, s, ctx);
        REQUIRE(d.Fired());
        REQUIRE(d.ruleIndex == 1);
        REQUIRE(d.action() == ActionKind::DrinkStrongest);
    }
}
