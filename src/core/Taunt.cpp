#include "Taunt.h"

#include <algorithm>

namespace ft
{

TauntStyle TauntStyle::Clamped() const noexcept
{
    TauntStyle s = *this;
    s.reach = std::clamp(s.reach, kReachMin, kReachMax);
    s.most = std::clamp(s.most, kMostMin, kMostMax);
    s.holdSeconds = std::clamp(s.holdSeconds, kHoldMin, kHoldMax);
    s.staminaCost = std::clamp(s.staminaCost, kCostMin, kCostMax);
    s.letGoDistance = std::max(s.letGoDistance, s.reach);
    return s;
}

TauntAim AimTaunt(ActorId self, ActorId target, std::span<const ActorView> allies, std::span<const ActorView> enemies)
{
    const auto among = [&](std::span<const ActorView> group) {
        return std::any_of(group.begin(), group.end(), [&](const ActorView &v) { return v.id == target; });
    };
    if (target == 0 || target == self)
        return {};
    if (among(enemies))
        return {TauntFocus::Enemy, target};
    if (among(allies))
        return {TauntFocus::Guard, target};
    return {};
}

TauntPlan PlanTaunt(ActorId self, std::span<const ActorView> allies, std::span<const ActorView> enemies, float reach,
                    int most, TauntAim aim)
{
    TauntPlan plan;
    // Guarding: the one guarded, and whoever of the party is helping them
    // up -- running over or kneeling by them -- unless that is the taunter,
    // on whom those enemies are already.
    ActorId guarded = 0, helper = 0;
    if (aim.focus == TauntFocus::Guard)
    {
        guarded = aim.who;
        for (const ActorView &a : allies)
            if (a.id == guarded && a.helping.by != self)
                helper = a.helping.by;
    }
    const auto concerned = [&](const ActorView &e) {
        switch (aim.focus)
        {
        case TauntFocus::Enemy:
            return e.id == aim.who;
        case TauntFocus::Guard:
            return e.target != 0 && (e.target == guarded || e.target == helper);
        case TauntFocus::Around:
            break;
        }
        return true;
    };
    const auto ofParty = [&](ActorId id) {
        return id != 0 && id != self &&
               std::any_of(allies.begin(), allies.end(), [&](const ActorView &a) { return a.id == id; });
    };

    struct Pick
    {
        ActorId id;
        bool peel;
        float distance;
    };
    std::vector<Pick> picks;
    bool near = false;
    bool offUs = false;
    bool seen = false; // an enemy within reach at all, for a guard's verdict
    for (const ActorView &e : enemies)
    {
        if (e.id == 0 || e.distance > reach)
            continue;
        seen = true;
        if (!concerned(e))
            continue;
        near = true;
        // Already on the taunter: nothing to do for this one.
        if (e.target == self)
            continue;
        offUs = true;
        // Their fight must know the taunter, or their selector would drop
        // the choice at once; and the taunter must see them, as one shouts
        // at whom one sees.
        if (!e.taunt.knowsUs || !e.taunt.inSight)
            continue;
        picks.push_back({e.id, ofParty(e.target), e.distance});
    }
    if (!near)
    {
        if (aim.focus == TauntFocus::Guard && seen)
            plan.why = TauntWhy::NoneOnThem;
        return plan;
    }
    if (!offUs)
    {
        plan.why = TauntWhy::AllOnUs;
        return plan;
    }
    if (picks.empty())
    {
        plan.why = TauntWhy::CannotTurn;
        return plan;
    }
    std::stable_sort(picks.begin(), picks.end(), [](const Pick &a, const Pick &b) {
        if (a.peel != b.peel)
            return a.peel;
        return a.distance < b.distance;
    });
    const std::size_t n = std::min(picks.size(), static_cast<std::size_t>(std::max(most, 1)));
    for (std::size_t i = 0; i < n; ++i)
        plan.enemies.push_back(picks[i].id);
    plan.why = TauntWhy::Turns;
    return plan;
}

const char *ToString(TauntWhy why) noexcept
{
    switch (why)
    {
    case TauntWhy::Turns:
        return "turns";
    case TauntWhy::NoneNear:
        return "none-near";
    case TauntWhy::AllOnUs:
        return "all-on-us";
    case TauntWhy::CannotTurn:
        return "cannot-turn";
    case TauntWhy::NoneOnThem:
        return "none-on-them";
    }
    return "?";
}

} // namespace ft
