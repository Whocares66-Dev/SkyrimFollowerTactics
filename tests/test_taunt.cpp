// Taunt: a follower drawing the enemies near onto themself (core/Taunt.h,
// core/Rule.h Taunt). No Skyrim.

#include <catch2/catch_test_macros.hpp>

#include "Build.h"
#include "core/Evaluator.h"
#include "core/Routes.h"
#include "core/Taunt.h"
#include "core/Vocabulary.h"

#include <string>
#include <vector>

using namespace ft;
using namespace ft::test;

namespace
{

constexpr ActorId kTank = 0xA2C94, kMage = 0xE1BA9, kBandit = 0x1001, kArcher = 0x1002, kChief = 0x1003, kWolf = 0x1004;

ActorView Enemy(ActorId id, float distance, ActorId target, bool knowsUs = true, bool inSight = true)
{
    ActorView e;
    e.id = id;
    e.health = {100.0f, 100.0f};
    e.distance = distance;
    e.target = target;
    e.taunt.knowsUs = knowsUs;
    e.taunt.inSight = inSight;
    return e;
}

// The tank in a fight with full stamina and the default reach; the mage
// and the player in the party.
Snapshot Fight()
{
    Snapshot s = Healthy();
    s.self = kTank;
    s.inCombat = true;
    s.stamina = {100.0f, 100.0f};
    s.tauntReach = TauntStyle{}.reach;
    s.tauntStaminaCost = 20.0f;
    s.allies.push_back({kMage, {100.0f, 100.0f}, 300.0f});
    s.allies.push_back({kPlayerFormID, {100.0f, 100.0f}, 200.0f});
    return s;
}

RuleSet TauntWhenAllyHit()
{
    Rule r;
    r.subject = SubjectKind::Self;
    r.predicate = PredicateKind::Any;
    r.actionTarget = ActionTargetKind::Self;
    r.FirstAction().kind = ActionKind::Taunt;
    r.label = "taunt";
    RuleSet rs;
    rs.rules.push_back(r);
    return rs;
}

Verdict Why(const Snapshot &s, EvalContext *shared = nullptr)
{
    EvalContext local;
    EvalContext &ctx = shared ? *shared : local;
    Trace trace;
    const auto d = Evaluate(TauntWhenAllyHit(), s, ctx, &trace);
    return d.Fired() ? Verdict::Fired : trace.at(0);
}

TauntPlan Plan(const Snapshot &s, int most = 3)
{
    return PlanTaunt(s.self, s.allies, s.enemies, s.tauntReach, most);
}

} // namespace

TEST_CASE("a taunt turns those pressing the party first, then the nearest, a few at most", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kWolf, 150.0f, 0));       // on no one, nearest
    s.enemies.push_back(Enemy(kBandit, 600.0f, kMage)); // on the mage
    s.enemies.push_back(Enemy(kArcher, 700.0f, kPlayerFormID));
    s.enemies.push_back(Enemy(kChief, 400.0f, 0x9999)); // on someone outside the party
    const TauntPlan plan = Plan(s);
    REQUIRE(plan.why == TauntWhy::Turns);
    REQUIRE(plan.enemies == std::vector<ActorId>{kBandit, kArcher, kWolf});
    REQUIRE(Plan(s, 1).enemies == std::vector<ActorId>{kBandit});
    // The default: two, so one taunt does not draw the whole fight.
    REQUIRE(Plan(s, TauntStyle{}.most).enemies == std::vector<ActorId>{kBandit, kArcher});
}

TEST_CASE("a taunt leaves alone those already on the taunter, out of reach, unknown or out of sight", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kBandit, 300.0f, kTank));             // on us already
    s.enemies.push_back(Enemy(kArcher, 900.0f, kMage));             // beyond 800
    s.enemies.push_back(Enemy(kChief, 300.0f, kMage, false, true)); // their fight does not know us
    s.enemies.push_back(Enemy(kWolf, 300.0f, kMage, true, false));  // out of sight
    const TauntPlan plan = Plan(s);
    REQUIRE(plan.enemies.empty());
    REQUIRE(plan.why == TauntWhy::CannotTurn);
    REQUIRE(Why(s) == Verdict::CannotTurn);

    s.enemies[3].taunt.inSight = true;
    REQUIRE(Plan(s).enemies == std::vector<ActorId>{kWolf});
}

TEST_CASE("a taunt falls through when every enemy near is on the taunter already", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kBandit, 300.0f, kTank));
    s.enemies.push_back(Enemy(kWolf, 500.0f, kTank));
    s.enemies.push_back(Enemy(kArcher, 1500.0f, kMage)); // far: not this taunt's
    REQUIRE(Plan(s).why == TauntWhy::AllOnUs);
    REQUIRE(Why(s) == Verdict::AllOnUs);
}

TEST_CASE("a taunt with no enemy near, or out of a fight, says so", "[taunt]")
{
    Snapshot s = Fight();
    REQUIRE(Why(s) == Verdict::NoEnemyNear);
    s.enemies.push_back(Enemy(kBandit, 2000.0f, kMage));
    REQUIRE(Why(s) == Verdict::NoEnemyNear);
    // No reach: the player, a runtime with no selector layout.
    s.enemies.push_back(Enemy(kWolf, 100.0f, kMage));
    s.tauntReach = 0.0f;
    REQUIRE(Why(s) == Verdict::NoEnemyNear);
    s.tauntReach = TauntStyle{}.reach;
    REQUIRE(Why(s) == Verdict::Fired);
    s.inCombat = false;
    REQUIRE(Why(s) != Verdict::Fired);
}

TEST_CASE("a taunt costs stamina", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kBandit, 300.0f, kMage));
    s.stamina.current = 19.0f;
    REQUIRE(Why(s) == Verdict::TooTired);
    REQUIRE(std::string(Explain(Verdict::TooTired, ActionKind::Taunt)) == "too tired to taunt");
    s.stamina.current = 20.0f;
    REQUIRE(Why(s) == Verdict::Fired);
}

TEST_CASE("a taunt waits its cooldown before the next, whoever it turned", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kBandit, 300.0f, kMage));
    EvalContext ctx;
    REQUIRE(Why(s, &ctx) == Verdict::Fired);
    s.enemies[0].target = kTank;
    s.enemies.push_back(Enemy(kWolf, 300.0f, kMage));
    s.now += 1.0;
    REQUIRE(Why(s, &ctx) == Verdict::ActionCooldown);
    s.now += MinimumCooldown(ActionKind::Taunt);
    REQUIRE(Why(s, &ctx) == Verdict::Fired);
}

TEST_CASE("a taunt is a follower's, in a fight, aimed at anyone but a corpse", "[taunt]")
{
    REQUIRE(RouteOf(ActionKind::Taunt, Performer::Follower) == Route::Taunt);
    REQUIRE(RouteOf(ActionKind::Taunt, Performer::Player) == Route::None);
    for (const auto target : {ActionTargetKind::Self, ActionTargetKind::Enemy, ActionTargetKind::Attacker,
                              ActionTargetKind::Ally, ActionTargetKind::Player, ActionTargetKind::Follower})
        REQUIRE(IsActionValidFor(target, ActionKind::Taunt));
    REQUIRE_FALSE(IsActionValidFor(ActionTargetKind::Corpse, ActionKind::Taunt));
    REQUIRE(IsActionValidIn(Moment::Combat, ActionKind::Taunt));
    REQUIRE_FALSE(IsActionValidIn(Moment::Idle, ActionKind::Taunt));
}

TEST_CASE("the taunt style keeps its numbers in range", "[taunt]")
{
    TauntStyle wild;
    wild.reach = 50000.0f;
    wild.most = 0;
    wild.holdSeconds = 60.0f;
    wild.staminaCost = -1.0f;
    wild.letGoDistance = 10.0f;
    const TauntStyle s = wild.Clamped();
    REQUIRE(s.reach == TauntStyle::kReachMax);
    REQUIRE(s.most == TauntStyle::kMostMin);
    REQUIRE(s.holdSeconds == TauntStyle::kHoldMax);
    REQUIRE(s.staminaCost == TauntStyle::kCostMin);
    REQUIRE(s.letGoDistance == s.reach);
}

TEST_CASE("a taunt is aimed by the rule's target: around, one enemy, or one of the party", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kBandit, 300.0f, kMage));
    REQUIRE(AimTaunt(kTank, kTank, s.allies, s.enemies).focus == TauntFocus::Around);
    REQUIRE(AimTaunt(kTank, 0, s.allies, s.enemies).focus == TauntFocus::Around);
    const TauntAim atBandit = AimTaunt(kTank, kBandit, s.allies, s.enemies);
    REQUIRE(atBandit.focus == TauntFocus::Enemy);
    REQUIRE(atBandit.who == kBandit);
    REQUIRE(AimTaunt(kTank, kMage, s.allies, s.enemies).focus == TauntFocus::Guard);
    REQUIRE(AimTaunt(kTank, kPlayerFormID, s.allies, s.enemies).focus == TauntFocus::Guard);
}

TEST_CASE("a taunt at one enemy turns that one alone", "[taunt]")
{
    Snapshot s = Fight();
    s.enemies.push_back(Enemy(kWolf, 150.0f, kMage));
    s.enemies.push_back(Enemy(kChief, 500.0f, kPlayerFormID));
    const TauntAim aim{TauntFocus::Enemy, kChief};
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).enemies == std::vector<ActorId>{kChief});

    s.enemies[1].target = kTank;
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).why == TauntWhy::AllOnUs);
    s.enemies[1].target = kPlayerFormID;
    s.enemies[1].taunt.inSight = false;
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).why == TauntWhy::CannotTurn);
    s.enemies[1].distance = 1200.0f;
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).why == TauntWhy::NoneNear);
}

TEST_CASE("a taunt guarding a fallen ally turns those on them and on whoever is helping them up", "[taunt]")
{
    constexpr ActorId kHelper = 0x2001;
    Snapshot s = Fight();
    s.allies[0].traits.Set(StatusKind::BleedingOut); // the mage is down
    s.allies[0].helping.by = kHelper;                // a third follower runs to them
    s.allies.push_back({kHelper, {100.0f, 100.0f}, 400.0f});
    s.enemies.push_back(Enemy(kBandit, 600.0f, kMage));
    s.enemies.push_back(Enemy(kArcher, 300.0f, kHelper));
    s.enemies.push_back(Enemy(kWolf, 100.0f, kPlayerFormID)); // on the player: not this guard's
    const TauntAim aim = AimTaunt(kTank, kMage, s.allies, s.enemies);
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).enemies ==
            std::vector<ActorId>{kArcher, kBandit});

    // Through the rule: IF Ally: Bleeding out THEN Ally: Taunt.
    Rule r;
    r.subject = SubjectKind::Ally;
    r.predicate = PredicateKind::Status;
    r.statusKind = StatusKind::BleedingOut;
    r.actionTarget = ActionTargetKind::Ally;
    r.FirstAction().kind = ActionKind::Taunt;
    RuleSet rs;
    rs.rules.push_back(r);
    EvalContext ctx;
    Trace trace;
    REQUIRE(Evaluate(rs, s, ctx, &trace).Fired());

    // No one on them or their helper, though enemies are near: the guard waits.
    s.enemies.erase(s.enemies.begin(), s.enemies.begin() + 2);
    EvalContext fresh;
    Trace why;
    REQUIRE_FALSE(Evaluate(rs, s, fresh, &why).Fired());
    REQUIRE(why.at(0) == Verdict::NoneOnThem);
}

TEST_CASE("a taunt guarding them leaves out the enemies on the taunter, when the taunter is the helper", "[taunt]")
{
    Snapshot s = Fight();
    s.allies[0].helping.by = kTank;
    s.enemies.push_back(Enemy(kBandit, 300.0f, kTank));
    const TauntAim aim{TauntFocus::Guard, kMage};
    REQUIRE(PlanTaunt(kTank, s.allies, s.enemies, s.tauntReach, 3, aim).why == TauntWhy::NoneOnThem);
}
