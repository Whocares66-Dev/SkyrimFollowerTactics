#include "Approach.h"

#include <algorithm>

namespace ft
{

ApproachStyle ApproachStyle::Clamped() const noexcept
{
    ApproachStyle s = *this;
    s.reach = std::clamp(s.reach, kReachMin, kReachMax);
    s.maxSeconds = std::clamp(s.maxSeconds, kMaxSecondsMin, kMaxSecondsMax);
    s.restSeconds = std::clamp(s.restSeconds, kRestMin, kRestMax);
    s.tries = std::clamp(s.tries, kTriesMin, kTriesMax);
    return s;
}

double ApproachSecondsFor(float distance, double maxSeconds) noexcept
{
    const double d = distance > 0.0f ? static_cast<double>(distance) : 0.0;
    const double top = (std::max)(maxSeconds, kApproachMinSeconds);
    return std::clamp(kApproachBaseSeconds + d / kApproachUnitsPerSecond, kApproachMinSeconds, top);
}

bool YieldsTo(const GiveClaim &claim, std::uint32_t self, float distance, float handReach) noexcept
{
    if (claim.by == 0 || claim.by == self)
        return false;
    if (claim.justGiven || claim.healing)
        return true;
    if (distance <= handReach && claim.distance > handReach)
        return false;
    return distance > claim.distance - kClaimTakeOverMargin;
}

const char *ToString(ApproachEnd end) noexcept
{
    switch (end)
    {
    case ApproachEnd::None:
        return "walking";
    case ApproachEnd::Arrived:
        return "arrived";
    case ApproachEnd::Timeout:
        return "not there in time";
    case ApproachEnd::Stalled:
        return "not getting any closer";
    case ApproachEnd::Superseded:
        return "someone else saw to it";
    case ApproachEnd::TargetGone:
        return "the one it was for is gone";
    case ApproachEnd::TargetDown:
        return "the one it was for went down";
    case ApproachEnd::NotNeeded:
        return "no longer needed";
    case ApproachEnd::PotionGone:
        return "the potion is no longer carried";
    case ApproachEnd::GiverDown:
        return "the giver is down";
    case ApproachEnd::CombatOver:
        return "the fight is over";
    case ApproachEnd::Abandoned:
        return "abandoned";
    }
    return "?";
}

bool RestsAfter(ApproachEnd end) noexcept
{
    return end == ApproachEnd::Timeout || end == ApproachEnd::Stalled;
}

ApproachState BeginApproach(double now, float distance, double maxSeconds) noexcept
{
    ApproachState state;
    state.startedAt = now;
    state.lastAt = now;
    state.deadline = now + ApproachSecondsFor(distance, maxSeconds);
    state.bestDistance = distance;
    state.progressAt = now;
    return state;
}

ApproachEnd AdvanceApproach(ApproachState &state, const ApproachSeen &seen, double now, float reach) noexcept
{
    // Knocked about since the last step: every clock moves on by as long,
    // within the allowance, so the stand-still is not counted against them.
    const double step = (std::max)(0.0, now - state.lastAt);
    state.lastAt = now;
    if (seen.giverKnocked && state.pausedFor < kMaxPausedSeconds)
    {
        const double paused = (std::min)(step, kMaxPausedSeconds - state.pausedFor);
        state.pausedFor += paused;
        state.deadline += paused;
        state.progressAt += paused;
        if (state.outOfCombatSince >= 0.0)
            state.outOfCombatSince += paused;
    }

    if (!seen.giverAble)
        return ApproachEnd::GiverDown;
    if (!seen.targetPresent)
        return ApproachEnd::TargetGone;
    if (seen.targetDown)
        return ApproachEnd::TargetDown;
    if (!seen.potionCarried)
        return ApproachEnd::PotionGone;
    if (seen.givenByAnother)
        return ApproachEnd::Superseded;
    if (seen.notNeeded)
        return ApproachEnd::NotNeeded;
    if (seen.distance <= reach)
        return ApproachEnd::Arrived;

    if (seen.giverInCombat)
        state.outOfCombatSince = -1.0;
    else if (state.outOfCombatSince < 0.0)
        state.outOfCombatSince = now;
    else if (now - state.outOfCombatSince >= kCombatGraceSeconds)
        return ApproachEnd::CombatOver;

    if (seen.distance <= state.bestDistance - kStallProgress)
    {
        state.bestDistance = seen.distance;
        state.progressAt = now;
    }
    else if (now - state.progressAt >= kStallSeconds)
        return ApproachEnd::Stalled;

    if (now >= state.deadline)
        return ApproachEnd::Timeout;
    return ApproachEnd::None;
}

} // namespace ft
