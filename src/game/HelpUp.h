#pragma once
// A follower raising one of the party from bleedout (core/HelpUp.h has the
// rules and why). The rule fires when the fallen is within a step or two;
// this holds the helper by them with a small combat area of the engine's
// own kind (game/CombatArea.h), so the combat AI keeps them fighting there
// rather than chasing off, and steps the attempt each tick: a clear moment
// by them and the fallen stands with 30% of their health (core/HelpUp.h);
// the helper pays in stamina.

#include "core/Approach.h"
#include "core/HelpUp.h"
#include "game/Actions.h"

#include <cstdint>
#include <string_view>

namespace RE
{
class Actor;
} // namespace RE

namespace ft::game
{

// The tuning in force. Defaults for now; the Settings page, and one day a
// follower's traits, are to set it.
[[nodiscard]] const ft::HelpUpStyle &CurrentHelpUpStyle();

// Begin an attempt: `helper` raising `target`; with `run`, drawn over to
// them first when further than the reach (Run to help up). Requested, or
// why not: CannotReach for a run with no way to draw them.
[[nodiscard]] ActionResult RequestHelpUp(RE::Actor *helper, RE::Actor *target, bool run, int ruleIndex,
                                         std::string_view ruleName);

// An attempt of theirs under way: their other rules wait (Tactics.cpp,
// MidRequest).
[[nodiscard]] bool IsHelpingUp(const RE::Actor *actor);

// Fighting on after an attempt given up, until the rest is over.
[[nodiscard]] bool HelpUpResting(const RE::Actor *actor, double now);

// Who is raising `targetId` right now: the helper as the claim's `by`, or
// an empty claim (Snapshot's ActorView::helping).
[[nodiscard]] ft::GiveClaim HelpClaimOn(std::uint32_t targetId);

// Raised from bleedout once already this fight (ActorView::helpedUp).
[[nodiscard]] bool RaisedThisFight(std::uint32_t targetId);

// Each tick, fighting or not: an attempt must not outlive its fight.
void TickHelpUps(double now);

// Let every attempt go: the save message. The areas go back first.
void EndAllHelpUps(const char *why);

// Forget everything: a game load. The handles mean nothing in it.
void ResetHelpUps();

} // namespace ft::game
