#pragma once
// A follower walking over to hand a potion to someone further than a hand's
// reach (core/Approach.h for the steps, game/CombatArea.h for the walk).
// A request in flight, as a cast or a blow is: the follower's other rules
// wait while it lasts (Tactics.cpp, MidRequest), it is stepped every tick,
// and rule.resolved says what came of it. Game thread.

#include "core/Approach.h"
#include "game/Actions.h"

#include <cstdint>
#include <string_view>

namespace RE
{
class Actor;
} // namespace RE

namespace ft::game
{

// Draw `giver` to `target` and hand them the potion `potionForm` once they
// are within reach. Requested when the walk has begun; CannotReach when the
// giver could not be drawn (not fighting, or no combat areas here).
[[nodiscard]] ActionResult RequestApproach(RE::Actor *giver, std::uint32_t potionForm, RE::Actor *target, int ruleIndex,
                                           std::string_view ruleName);

// Whether `actor` is walking over to give right now.
[[nodiscard]] bool IsApproaching(const RE::Actor *actor);

// Staggered, knocked down, getting up or ragdolled: not on their feet to
// act, through no fault of what they were asked. A walk's clocks stand
// still for it; a help up's moment starts again (game/HelpUp.cpp).
[[nodiscard]] bool KnockedAbout(RE::Actor *actor);

// Whether `actor` gave up a walk as stuck or too slow a moment ago, and
// fights on a while before being drawn again: the give reach stays a
// hand's until then (Sensors.cpp).
[[nodiscard]] bool ApproachResting(const RE::Actor *actor, double now);

// Whether `giver` has given up walking to `targetId` for a while, after
// walks to them that failed `tries` times running (ApproachStyle).
[[nodiscard]] bool WalkGivenUp(const RE::Actor *giver, std::uint32_t targetId, double now);

// A potion handed by `giverId` to `targetId`, by hand or on arrival: every
// other give to them stands back a moment, and any walk to them ends.
void NoteGiven(std::uint32_t giverId, std::uint32_t targetId);

// Who is seeing to `targetId` now: a walk to them, or a potion just given
// (core/Approach.h, GiveClaim). Read into each ally's view (Sensors.cpp).
[[nodiscard]] ft::GiveClaim GiveClaimOn(std::uint32_t targetId, double now);

// Every tick: each walk handed over, kept going or let go.
void TickApproaches(double now);

// Let every walk go now: the save message (nothing of ours in the file) and
// the quit.
void EndAllApproaches(const char *why);

// Forget every walk: a load, where the handles mean nothing any more.
void ResetApproaches();

} // namespace ft::game
