#pragma once
// A follower raising one of the party from bleedout (core/Rule.h, HelpUp).
//
// Not a full heal: the one raised stands with a share of their health
// (30%), enough to fight on and less than a healing spell or a potion
// gives -- and never below the engine's own threshold for standing them
// up, which a record may set higher. Vanilla bleedout itself is left as it
// is; this only ends it sooner. The price is the helper's: they must stay by
// the fallen, not knocked about, for a moment (1.5 s), fighting on all the
// while within a small circle about them; a stagger or being pushed away
// starts that moment again, and after a while (4 s) the attempt is given
// up. Only a raise succeeds pays: a share of the helper's stamina, the
// engine's own value, so a stamina overhaul's exhaustion comes along with
// it. Once a fight per one raised. No Skyrim.

#include "Approach.h"

#include <cstdint>

namespace ft
{

// The tuning a player can change (one day a follower's traits, which would
// adjust these per follower; nothing here asks where they came from).
struct HelpUpStyle
{
    // How close the fallen must be: a step or two. Within it the rule
    // fires and the helper stays; further, it waits.
    float reach{200.0f};
    // How long the helper must stay by them, not knocked about, in one go.
    double holdSeconds{1.5};
    // How long an attempt may take in all before it is given up.
    double maxSeconds{4.0};
    // What a raise costs the helper: this share of their maximum stamina,
    // paid on success. Zero is free.
    float staminaCost{0.30f};
    // The share of their maximum health the one raised stands with
    // (decided 2026-12-04, after play: 30%).
    float raiseHealth{0.30f};
    // After an attempt given up, how long the helper fights on before
    // trying again.
    double restSeconds{5.0};

    static constexpr float kReachMin = 100.0f, kReachMax = 600.0f;
    static constexpr double kHoldMin = 0.0, kHoldMax = 5.0;
    static constexpr double kMaxMin = 1.0, kMaxMax = 15.0;
    static constexpr float kCostMin = 0.0f, kCostMax = 1.0f;
    static constexpr float kRaiseMin = 0.05f, kRaiseMax = 0.9f;
    static constexpr double kRestMin = 0.0, kRestMax = 30.0;

    [[nodiscard]] HelpUpStyle Clamped() const noexcept;
    [[nodiscard]] bool operator==(const HelpUpStyle &) const = default;
};

enum class HelpUpEnd : std::uint8_t
{
    None,       // still at it
    Raised,     // they stood the moment out: the fallen is raised
    AlreadyUp,  // the fallen stood up some other way: a heal, the engine's own recovery
    TargetGone, // the fallen is dead or unloaded
    HelperDown, // the helper is bleeding out, dead or unloaded
    Timeout,    // not a clear moment by them in the time allowed
    Unreached,  // run over to them, and not there in time or not getting closer
    CombatOver, // the fight ended; the engine stands them up itself
    Abandoned   // the save or a load ended it
};

[[nodiscard]] const char *ToString(HelpUpEnd end) noexcept;

// Whether the helper should rest from helping after this end.
[[nodiscard]] bool RestsAfter(HelpUpEnd end) noexcept;

struct HelpUpState
{
    double startedAt{0.0};
    double deadline{0.0};
    double heldSince{0.0};         // since when they have stayed by them, not knocked about
    double outOfCombatSince{-1.0}; // the helper first seen out of the fight; -1 while in it
    // Run to help up, from further than the reach: the walk over first, as
    // a give's (core/Approach.h -- its time by the distance, its stall, its
    // clocks standing still while knocked about), and the moment by them
    // once within reach.
    bool walking{false};
    ApproachState walk{};
    // What broke the moment by them, for the log: how many times a clear
    // stretch was ended by a knock, and by a step out of reach. A knock
    // that lasts several ticks is one.
    int knocks{0};
    int strays{0};
    bool clear{true}; // the last step was a clear one
};

// An attempt begun `distance` from the fallen. `maxWalkSeconds` bounds a
// walk over (ApproachStyle::maxSeconds); a walk there is only for Run to
// help up, and only from further than the reach.
[[nodiscard]] HelpUpState BeginHelpUp(double now, const HelpUpStyle &style, float distance = 0.0f, bool run = false,
                                      double maxWalkSeconds = kApproachMaxSeconds) noexcept;

// What the game reads each tick while an attempt lasts.
struct HelpUpSeen
{
    bool targetPresent{true}; // alive, loaded
    bool targetDown{true};    // still bleeding out
    float distance{0.0f};     // helper to the fallen, centre to centre
    bool helperAble{true};    // alive, loaded, not bleeding out
    bool helperInCombat{true};
    bool helperKnocked{false}; // staggered, knocked down, getting up, ragdolled
};

// The step from what is seen. Everything that makes the raise pointless or
// impossible is asked first; a knock or a step too far starts the moment
// again rather than ending the attempt, and only the time allowed does.
[[nodiscard]] HelpUpEnd AdvanceHelpUp(HelpUpState &state, const HelpUpSeen &seen, double now,
                                      const HelpUpStyle &style) noexcept;

// The health at which the engine stands someone up from bleedout: their
// own value where the record overrides it (an NPC's Bleedout Override),
// else the game's share (fBleedoutDefault, 0.15 in Skyrim.esm) of their
// maximum health -- as 1.6.1170's 26389 works it out.
[[nodiscard]] float BleedoutThreshold(bool overridden, float overrideHealth, float defaultShare,
                                      float maxHealth) noexcept;

// How much health to restore to raise them: up to `share` of their maximum,
// or a point over the engine's threshold where that is higher, so they do
// stand; never past their maximum, and nothing if they are there.
[[nodiscard]] float RaiseAmount(float currentHealth, float maxHealth, float threshold, float share) noexcept;

} // namespace ft
