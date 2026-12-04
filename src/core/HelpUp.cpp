#include "HelpUp.h"

#include "Approach.h"

#include <algorithm>

namespace ft
{

HelpUpStyle HelpUpStyle::Clamped() const noexcept
{
    HelpUpStyle s = *this;
    s.reach = std::clamp(s.reach, kReachMin, kReachMax);
    s.holdSeconds = std::clamp(s.holdSeconds, kHoldMin, kHoldMax);
    s.maxSeconds = std::clamp(s.maxSeconds, kMaxMin, kMaxMax);
    s.staminaCost = std::clamp(s.staminaCost, kCostMin, kCostMax);
    s.raiseHealth = std::clamp(s.raiseHealth, kRaiseMin, kRaiseMax);
    s.restSeconds = std::clamp(s.restSeconds, kRestMin, kRestMax);
    return s;
}

const char *ToString(HelpUpEnd end) noexcept
{
    switch (end)
    {
    case HelpUpEnd::None:
        return "helping up";
    case HelpUpEnd::Raised:
        return "raised";
    case HelpUpEnd::AlreadyUp:
        return "already up";
    case HelpUpEnd::TargetGone:
        return "the fallen is gone";
    case HelpUpEnd::HelperDown:
        return "the helper is down";
    case HelpUpEnd::Timeout:
        return "no clear moment by them in time";
    case HelpUpEnd::CombatOver:
        return "the fight is over";
    case HelpUpEnd::Abandoned:
        return "abandoned";
    }
    return "?";
}

bool RestsAfter(HelpUpEnd end) noexcept
{
    return end == HelpUpEnd::Timeout;
}

HelpUpState BeginHelpUp(double now, const HelpUpStyle &style) noexcept
{
    HelpUpState state;
    state.startedAt = now;
    state.deadline = now + (std::max)(style.maxSeconds, style.holdSeconds);
    state.heldSince = now;
    return state;
}

HelpUpEnd AdvanceHelpUp(HelpUpState &state, const HelpUpSeen &seen, double now, const HelpUpStyle &style) noexcept
{
    if (!seen.helperAble)
        return HelpUpEnd::HelperDown;
    if (!seen.targetPresent)
        return HelpUpEnd::TargetGone;
    if (!seen.targetDown)
        return HelpUpEnd::AlreadyUp;

    // The engine says "out of combat" for a moment and back again; the
    // attempt outlasts a blink of it, as a walk does.
    if (seen.helperInCombat)
        state.outOfCombatSince = -1.0;
    else if (state.outOfCombatSince < 0.0)
        state.outOfCombatSince = now;
    else if (now - state.outOfCombatSince >= kCombatGraceSeconds)
        return HelpUpEnd::CombatOver;

    // Knocked about, or pushed out of reach: the moment starts again,
    // counted once per break by what broke it.
    if (seen.helperKnocked || seen.distance > style.reach)
    {
        if (state.clear)
            ++(seen.helperKnocked ? state.knocks : state.strays);
        state.clear = false;
        state.heldSince = now;
    }
    else
    {
        state.clear = true;
        if (now - state.heldSince >= style.holdSeconds)
            return HelpUpEnd::Raised;
    }

    if (now >= state.deadline)
        return HelpUpEnd::Timeout;
    return HelpUpEnd::None;
}

float BleedoutThreshold(bool overridden, float overrideHealth, float defaultShare, float maxHealth) noexcept
{
    if (overridden)
        return (std::max)(0.0f, overrideHealth);
    return (std::max)(0.0f, defaultShare) * (std::max)(0.0f, maxHealth);
}

float RaiseAmount(float currentHealth, float maxHealth, float threshold, float share) noexcept
{
    if (maxHealth <= 0.0f)
        return 0.0f;
    // A point over the threshold: standing them up wants health at or above
    // it, and a share that rounds just under would leave them down.
    const float target = (std::min)(maxHealth, (std::max)((std::max)(0.0f, share) * maxHealth, threshold + 1.0f));
    return (std::max)(0.0f, target - currentHealth);
}

} // namespace ft
