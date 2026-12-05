#pragma once
// A follower walking to the one a potion is for (core/Rule.h, Give). The
// give rule fires while they are further than a hand's reach and within
// the approach reach; the game then draws the giver towards the one given
// to -- a combat area of the engine's own kind, centred on them, so the
// combat AI walks the giver there without leaving the fight
// (game/CombatArea.h) -- and each tick asks this what comes next: hand it
// over, keep walking, or let go. No Skyrim.

#include <cstdint>

namespace ft
{

// How long a giver is drawn before it is given up, by how far they have to
// go. Measured in the game: a follower crosses a fight at 230-270 units a
// second running, and nearer 110 while blocking or drinking on the way; the
// allowance is the slow pace plus a moment to turn, within a floor and a
// ceiling, so a long walk is not cut off halfway and one that cannot get
// there (a ledge, water, a door) is back to their own fight soon.
inline constexpr double kApproachBaseSeconds = 2.0;
inline constexpr double kApproachUnitsPerSecond = 150.0;
inline constexpr double kApproachMinSeconds = 4.0;
inline constexpr double kApproachMaxSeconds = 12.0;

// While the giver is knocked about -- staggered, knocked down, ragdolled --
// the walk's clocks stand still, up to this much in all, so a follower
// thrown by a mammoth is not given up for lying in the grass, and one that
// never stands up again still lets go.
inline constexpr double kMaxPausedSeconds = 6.0;

// The engine says "out of combat" for a moment and back again -- after a
// menu closes, between targets: the walk outlasts a blink of it.
inline constexpr double kCombatGraceSeconds = 1.5;

// A walk that has not come closer by this much in this long is stuck, not
// slow: given up before its deadline.
inline constexpr double kStallSeconds = 3.0;
inline constexpr float kStallProgress = 32.0f;

// After a walk is given up as stuck or too slow, the giver fights a while
// before trying the same again, rather than being drawn straight back.
inline constexpr double kApproachRestSeconds = 3.0;

// So many walks to the same one given up as stuck or too slow, and the
// giver stops walking to them for a while: a chain of hopeless walks ends.
inline constexpr int kApproachTries = 3;
inline constexpr double kApproachGiveUpSeconds = 20.0;

// The tuning a player can change (Settings page; one day a follower's
// traits): how far a giver will walk, how long a walk may take at most,
// how long they fight on after one fails, and how many fail before they
// give the one it was for up for a while.
struct ApproachStyle
{
    float reach{1536.0f};
    double maxSeconds{kApproachMaxSeconds};
    double restSeconds{kApproachRestSeconds};
    int tries{kApproachTries};

    // The ranges the page offers; a value read from a save is held to them.
    static constexpr float kReachMin = 512.0f, kReachMax = 3072.0f;
    static constexpr double kMaxSecondsMin = kApproachMinSeconds, kMaxSecondsMax = 20.0;
    static constexpr double kRestMin = 0.0, kRestMax = 10.0;
    static constexpr int kTriesMin = 1, kTriesMax = 6;

    [[nodiscard]] ApproachStyle Clamped() const noexcept;
    [[nodiscard]] bool operator==(const ApproachStyle &) const = default;
};

[[nodiscard]] double ApproachSecondsFor(float distance, double maxSeconds = kApproachMaxSeconds) noexcept;

enum class ApproachEnd : std::uint8_t
{
    None,       // still walking
    Arrived,    // within reach: hand it over
    Timeout,    // not there in time
    Stalled,    // not getting any closer
    Superseded, // another of the party gave it, or is nearer and took it over
    TargetGone, // the one it was for is dead or unloaded
    TargetDown, // the one it was for went down on the way: a bottle is not for the fallen
    NotNeeded,  // the bottle would do nothing for them now: someone else saw to it
    PotionGone, // the bottle left the giver's bag on the way
    GiverDown,  // the giver is bleeding out, dead or unloaded
    CombatOver, // the fight ended; the area is a fight's
    Abandoned   // the save or a load ended it
};

[[nodiscard]] const char *ToString(ApproachEnd end) noexcept;

// Whether the giver should rest from walking after this end (above).
[[nodiscard]] bool RestsAfter(ApproachEnd end) noexcept;

// What was asked, and what the walk has come to so far.
struct ApproachState
{
    double startedAt{0.0};
    double deadline{0.0};
    float bestDistance{0.0f};      // the closest they have been
    double progressAt{0.0};        // when they last came closer by kStallProgress
    double outOfCombatSince{-1.0}; // when the giver was first seen out of the fight; -1 while in it
    double lastAt{0.0};            // the last step, for the time the giver was knocked about
    double pausedFor{0.0};         // how long the clocks have stood still in all
};

[[nodiscard]] ApproachState BeginApproach(double now, float distance, double maxSeconds = kApproachMaxSeconds) noexcept;

// What the game reads each tick while the walk lasts.
struct ApproachSeen
{
    bool targetPresent{true}; // alive, loaded
    bool targetDown{false};   // bleeding out
    float distance{0.0f};     // giver to target, centre to centre, as the give's reach is measured
    bool notNeeded{false};    // the bottle would do nothing for them now (Snapshot.h, PotionStillWanted)
    bool potionCarried{true}; // the bottle chosen is still in the giver's bag
    bool giverAble{true};     // alive, loaded, not bleeding out
    bool giverInCombat{true};
    bool giverKnocked{false};   // staggered, knocked down or ragdolled: not walking, through no fault of the walk
    bool givenByAnother{false}; // someone else handed them a potion a moment ago
};

// The step from what is seen; keeps the state's account of the walk.
// Arrival is asked before the clock, so a giver who reaches them on the
// deadline's own tick still gives; everything that makes the bottle
// pointless or impossible is asked before arrival, so a potion is not
// handed to someone who no longer needs it.
[[nodiscard]] ApproachEnd AdvanceApproach(ApproachState &state, const ApproachSeen &seen, double now,
                                          float reach) noexcept;

// Who else is seeing to one of the party (Snapshot's ActorView::giving):
// another giver walking to them, and how far that giver still is, or a
// potion handed to them a moment ago.
struct GiveClaim
{
    std::uint32_t by{0}; // the giver, by FormID (an ActorId)
    float distance{0.0f};
    bool justGiven{false};
    // Not a giver: one of the party casting a healing spell at them -- one
    // of our casts armed for them, or a hand charging or casting a heal
    // with them as its target. A bottle as well would heal twice what one
    // needed, so no one else gives them one while it lasts. `by` is the
    // caster.
    bool healing{false};
};

// A giver nearer than the one walking by this much takes the walk over;
// within a hand's reach, against a walker who is not, always.
inline constexpr float kClaimTakeOverMargin = 300.0f;
// A potion handed over keeps every other give to them off this long: it
// takes the engine a moment to stand them up.
inline constexpr double kJustGivenSeconds = 2.5;

// Whether a give from `self`, `distance` away, leaves this one to the claim.
[[nodiscard]] bool YieldsTo(const GiveClaim &claim, std::uint32_t self, float distance, float handReach) noexcept;

} // namespace ft
