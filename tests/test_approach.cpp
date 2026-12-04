// A follower walking to the one a potion is for (core/Approach.h). No Skyrim.

#include <catch2/catch_test_macros.hpp>

#include "core/Approach.h"
#include "core/Snapshot.h"

#include <string>

using namespace ft;

namespace
{

constexpr float kReach = 256.0f;

ApproachSeen Walking(float distance = 800.0f)
{
    ApproachSeen seen;
    seen.distance = distance;
    return seen;
}

} // namespace

TEST_CASE("a walk keeps going until the giver is within reach", "[approach]")
{
    ApproachState state = BeginApproach(100.0, 800.0f);
    REQUIRE(state.startedAt == 100.0);
    REQUIRE(state.deadline == 100.0 + ApproachSecondsFor(800.0f));

    REQUIRE(AdvanceApproach(state, Walking(800.0f), 100.5, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(300.0f), 102.0, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(256.0f), 102.5, kReach) == ApproachEnd::Arrived);
    REQUIRE(AdvanceApproach(state, Walking(40.0f), 103.0, kReach) == ApproachEnd::Arrived);
}

TEST_CASE("the time allowed grows with the distance, within bounds", "[approach]")
{
    REQUIRE(ApproachSecondsFor(0.0f) == kApproachMinSeconds);
    REQUIRE(ApproachSecondsFor(300.0f) == kApproachMinSeconds);
    REQUIRE(ApproachSecondsFor(900.0f) == 2.0 + 900.0 / 150.0);
    REQUIRE(ApproachSecondsFor(1500.0f) == kApproachMaxSeconds);
    REQUIRE(ApproachSecondsFor(5000.0f) == kApproachMaxSeconds);
    // Measured in the game: 1529 units took longer than the old six seconds.
    REQUIRE(ApproachSecondsFor(1529.0f) > 6.0);
}

TEST_CASE("a walk that does not get there in time is given up", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 900.0f); // 8 s allowed
    // Closing steadily, but not fast enough.
    float d = 900.0f;
    // Half-second steps to 7.5 s, counted whole so the clock does not drift.
    for (int step = 0; step < 16; ++step)
    {
        REQUIRE(AdvanceApproach(state, Walking(d), step * 0.5, kReach) == ApproachEnd::None);
        d -= 40.0f;
    }
    REQUIRE(AdvanceApproach(state, Walking(d), 8.0, kReach) == ApproachEnd::Timeout);
    REQUIRE(RestsAfter(ApproachEnd::Timeout));
}

TEST_CASE("arrival on the deadline's own tick still gives", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 300.0f);
    REQUIRE(AdvanceApproach(state, Walking(100.0f), state.deadline, kReach) == ApproachEnd::Arrived);
}

TEST_CASE("a walk that gets no closer is given up before its deadline", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 1200.0f);
    REQUIRE(AdvanceApproach(state, Walking(1200.0f), 1.0, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1190.0f), 2.0, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1210.0f), 2.9, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1195.0f), 3.0, kReach) == ApproachEnd::Stalled);
    REQUIRE(RestsAfter(ApproachEnd::Stalled));
}

TEST_CASE("coming closer keeps a walk from stalling", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 1200.0f);
    // Blocking for a while, then on again: progress resets the stall clock.
    REQUIRE(AdvanceApproach(state, Walking(1200.0f), 2.5, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1100.0f), 2.9, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1100.0f), 5.5, kReach) == ApproachEnd::None);
    REQUIRE(AdvanceApproach(state, Walking(1000.0f), 5.8, kReach) == ApproachEnd::None);
    REQUIRE(state.bestDistance == 1000.0f);
}

TEST_CASE("a walk with nothing left to do ends before it arrives", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 800.0f);

    ApproachSeen gone = Walking(50.0f);
    gone.targetPresent = false;
    REQUIRE(AdvanceApproach(state, gone, 1.0, kReach) == ApproachEnd::TargetGone);

    // Healed by someone else on the way: the bottle stays in the bag, even
    // at arm's length.
    ApproachSeen whole = Walking(50.0f);
    whole.notNeeded = true;
    REQUIRE(AdvanceApproach(state, whole, 1.0, kReach) == ApproachEnd::NotNeeded);

    // Gone down on the way: a bottle is not for the fallen, even at arm's
    // length, and the giver does not rest for it.
    ApproachSeen fallen = Walking(50.0f);
    fallen.targetDown = true;
    REQUIRE(AdvanceApproach(state, fallen, 1.0, kReach) == ApproachEnd::TargetDown);

    ApproachSeen spent = Walking(50.0f);
    spent.potionCarried = false;
    REQUIRE(AdvanceApproach(state, spent, 1.0, kReach) == ApproachEnd::PotionGone);

    ApproachSeen down = Walking(50.0f);
    down.giverAble = false;
    REQUIRE(AdvanceApproach(state, down, 1.0, kReach) == ApproachEnd::GiverDown);

    for (const auto end :
         {ApproachEnd::Arrived, ApproachEnd::TargetGone, ApproachEnd::TargetDown, ApproachEnd::NotNeeded,
          ApproachEnd::PotionGone, ApproachEnd::GiverDown, ApproachEnd::CombatOver})
        REQUIRE_FALSE(RestsAfter(end));
}

TEST_CASE("a blink out of the fight does not end the walk", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 1000.0f);
    ApproachSeen out = Walking(900.0f);
    out.giverInCombat = false;
    REQUIRE(AdvanceApproach(state, out, 1.0, kReach) == ApproachEnd::None);
    out.distance = 850.0f;
    REQUIRE(AdvanceApproach(state, out, 2.0, kReach) == ApproachEnd::None);
    // Back in the fight: the blink is forgotten.
    REQUIRE(AdvanceApproach(state, Walking(800.0f), 2.4, kReach) == ApproachEnd::None);
    REQUIRE(state.outOfCombatSince < 0.0);
    out.distance = 750.0f;
    REQUIRE(AdvanceApproach(state, out, 3.0, kReach) == ApproachEnd::None);
    out.distance = 700.0f;
    REQUIRE(AdvanceApproach(state, out, 4.0, kReach) == ApproachEnd::None);
}

TEST_CASE("the fight ending lets go of the walk, unless they are there", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 1000.0f);
    ApproachSeen over = Walking(800.0f);
    over.giverInCombat = false;
    REQUIRE(AdvanceApproach(state, over, 1.0, kReach) == ApproachEnd::None);
    over.distance = 750.0f;
    REQUIRE(AdvanceApproach(state, over, 1.0 + kCombatGraceSeconds, kReach) == ApproachEnd::CombatOver);
    over.distance = 100.0f;
    REQUIRE(AdvanceApproach(state, over, 4.0, kReach) == ApproachEnd::Arrived);
}

TEST_CASE("every end of a walk says what it was", "[approach]")
{
    for (const auto end :
         {ApproachEnd::None, ApproachEnd::Arrived, ApproachEnd::Timeout, ApproachEnd::Stalled, ApproachEnd::TargetGone,
          ApproachEnd::TargetDown, ApproachEnd::NotNeeded, ApproachEnd::PotionGone, ApproachEnd::GiverDown,
          ApproachEnd::CombatOver, ApproachEnd::Abandoned})
        REQUIRE(std::string(ToString(end)) != "?");
}

TEST_CASE("the clocks stand still while the giver is knocked about, within an allowance", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 1200.0f, 12.0);
    const double deadline = state.deadline;
    ApproachSeen knocked = Walking(1200.0f);
    knocked.giverKnocked = true;
    // Down for 4 s: not stalled, and the deadline moves on by as long.
    for (int step = 1; step <= 8; ++step)
        REQUIRE(AdvanceApproach(state, knocked, step * 0.5, kReach) == ApproachEnd::None);
    REQUIRE(state.deadline == deadline + 4.0);
    REQUIRE(state.pausedFor == 4.0);
    // Up again and walking.
    REQUIRE(AdvanceApproach(state, Walking(1100.0f), 4.5, kReach) == ApproachEnd::None);

    // Never getting up: the allowance runs out, and the walk is let go.
    ApproachState stuck = BeginApproach(0.0, 1200.0f, 12.0);
    ApproachEnd end = ApproachEnd::None;
    int step = 1;
    for (; step < 60 && end == ApproachEnd::None; ++step)
        end = AdvanceApproach(stuck, knocked, step * 0.5, kReach);
    REQUIRE(end == ApproachEnd::Stalled);
    REQUIRE(stuck.pausedFor == kMaxPausedSeconds);
    REQUIRE(step * 0.5 < 12.0);
}

TEST_CASE("a walk ends when someone else gives them one", "[approach]")
{
    ApproachState state = BeginApproach(0.0, 800.0f);
    ApproachSeen seen = Walking(500.0f);
    seen.givenByAnother = true;
    REQUIRE(AdvanceApproach(state, seen, 1.0, kReach) == ApproachEnd::Superseded);
    // Even at arm's length: the potion just given is the one they needed.
    seen.distance = 100.0f;
    REQUIRE(AdvanceApproach(state, seen, 1.0, kReach) == ApproachEnd::Superseded);
    REQUIRE_FALSE(RestsAfter(ApproachEnd::Superseded));
}

TEST_CASE("one giver at a time sees to someone, unless another is a good deal nearer", "[approach]")
{
    constexpr std::uint32_t kLydia = 0xA2C94, kJenassa = 0xE1BA9;
    constexpr float kHand = 256.0f;

    // No one on it.
    REQUIRE_FALSE(YieldsTo(GiveClaim{}, kLydia, 900.0f, kHand));
    // Their own walk is no claim against them.
    REQUIRE_FALSE(YieldsTo(GiveClaim{kLydia, 800.0f, false}, kLydia, 900.0f, kHand));

    // Jenassa is walking, 800 away: Lydia at 900 or 600 leaves it to Jenassa.
    const GiveClaim walking{kJenassa, 800.0f, false};
    REQUIRE(YieldsTo(walking, kLydia, 900.0f, kHand));
    REQUIRE(YieldsTo(walking, kLydia, 600.0f, kHand));
    // Lydia at 400 is a good deal nearer, and takes it over.
    REQUIRE_FALSE(YieldsTo(walking, kLydia, 400.0f, kHand));
    // Within a hand's reach against a walker who is not: always.
    REQUIRE_FALSE(YieldsTo(GiveClaim{kJenassa, 400.0f, false}, kLydia, 200.0f, kHand));
    // Both within a hand's reach: the first one has it.
    REQUIRE(YieldsTo(GiveClaim{kJenassa, 200.0f, false}, kLydia, 150.0f, kHand));

    // A potion just given: no one else gives, however near.
    REQUIRE(YieldsTo(GiveClaim{kJenassa, 0.0f, true}, kLydia, 50.0f, kHand));

    // Jenassa casting a heal at them: no one else gives, however near,
    // however far the caster stands -- a spell needs no walk.
    GiveClaim healing{kJenassa, 0.0f, false};
    healing.healing = true;
    REQUIRE(YieldsTo(healing, kLydia, 50.0f, kHand));
    REQUIRE(YieldsTo(healing, kLydia, 1500.0f, kHand));
    // Even within a hand's reach of them, where a walker far off would be
    // taken over: a heal on its way is not a walk to be beaten to them.
    healing.distance = 1000.0f;
    REQUIRE(YieldsTo(healing, kLydia, 200.0f, kHand));
    // Lydia's own heal is no claim against Lydia.
    healing.by = kLydia;
    REQUIRE_FALSE(YieldsTo(healing, kLydia, 50.0f, kHand));
}

TEST_CASE("the walk's tuning is held to its ranges", "[approach]")
{
    const ApproachStyle defaults;
    REQUIRE(defaults.reach == 1536.0f);
    REQUIRE(defaults.maxSeconds == kApproachMaxSeconds);
    REQUIRE(defaults.restSeconds == kApproachRestSeconds);
    REQUIRE(defaults.tries == kApproachTries);
    REQUIRE(defaults.Clamped() == defaults);

    ApproachStyle wild;
    wild.reach = 10.0f;
    wild.maxSeconds = 100.0;
    wild.restSeconds = -3.0;
    wild.tries = 0;
    const ApproachStyle held = wild.Clamped();
    REQUIRE(held.reach == ApproachStyle::kReachMin);
    REQUIRE(held.maxSeconds == ApproachStyle::kMaxSecondsMax);
    REQUIRE(held.restSeconds == ApproachStyle::kRestMin);
    REQUIRE(held.tries == ApproachStyle::kTriesMin);

    // A shorter longest walk cuts the time a long one is given.
    REQUIRE(ApproachSecondsFor(1500.0f, 6.0) == 6.0);
    REQUIRE(ApproachSecondsFor(1500.0f, 20.0) == 2.0 + 1500.0 / 150.0);
    // Never under the floor, whatever the slider says.
    REQUIRE(ApproachSecondsFor(100.0f, 1.0) == kApproachMinSeconds);
}

TEST_CASE("a potion is still wanted for what it restores, not only for health", "[approach]")
{
    // Restore Magicka carried to someone at full health and half magicka:
    // until 2026-12-04 the walk was called off at once as "no longer
    // needed", because only their health was asked.
    PotionNeedSeen magicka;
    magicka.restores = {Stat{50.0f, 100.0f}};
    REQUIRE(PotionStillWanted(magicka));

    // Whatever it restores already full: nothing to do.
    PotionNeedSeen full;
    full.restores = {Stat{100.0f, 100.0f}};
    REQUIRE_FALSE(PotionStillWanted(full));

    // A stat with no top read is not judged wanting.
    PotionNeedSeen unknownTop;
    unknownTop.restores = {Stat{0.0f, 0.0f}};
    REQUIRE_FALSE(PotionStillWanted(unknownTop));

    // Two restores, one of them wanting, is wanted.
    PotionNeedSeen both;
    both.restores = {Stat{100.0f, 100.0f}, Stat{10.0f, 80.0f}};
    REQUIRE(PotionStillWanted(both));
}

TEST_CASE("a lasting boon is wanted unless one as strong is already on them", "[approach]")
{
    // Fortify Health carried to someone unhurt: wanted, for the boon.
    PotionNeedSeen fortify;
    fortify.lasting = {RunningEffect{"Fortify Health", 50.0f}};
    REQUIRE(PotionStillWanted(fortify));

    // The same already running as strongly: a bottle spent for nothing.
    fortify.inForce = {RunningEffect{"Fortify Health", 50.0f}};
    REQUIRE_FALSE(PotionStillWanted(fortify));

    // A weaker one running: the stronger is still a gain.
    fortify.inForce = {RunningEffect{"Fortify Health", 20.0f}};
    REQUIRE(PotionStillWanted(fortify));

    // A full restore beside a boon not yet up: wanted for the boon.
    PotionNeedSeen mixed;
    mixed.restores = {Stat{100.0f, 100.0f}};
    mixed.lasting = {RunningEffect{"Resist Fire", 40.0f}};
    REQUIRE(PotionStillWanted(mixed));
}

TEST_CASE("an effect that was not read keeps the potion wanted; an empty bottle is not", "[approach]")
{
    PotionNeedSeen unread;
    unread.restores = {Stat{100.0f, 100.0f}};
    unread.unread = true;
    REQUIRE(PotionStillWanted(unread));

    REQUIRE_FALSE(PotionStillWanted(PotionNeedSeen{}));
}
