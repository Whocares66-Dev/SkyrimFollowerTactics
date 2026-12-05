#pragma once
// A follower drawing nearby enemies onto themself (core/Taunt.h has whom
// and why; dev/ACTIONS.md 10 the engine behind it). Each enemy turned is
// left as if its own target selector had just chosen the taunter: its
// pick, the moment it chose, a hold of a few seconds. The controller's own
// update then sets the target through the engine's own setter, and when
// the hold is over the engine scores its targets again and chooses as it
// would have. Nothing is hooked and nothing is held past the hold.

#include "core/Snapshot.h"
#include "core/Taunt.h"
#include "game/Actions.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace RE
{
class Actor;
} // namespace RE

namespace ft::game
{

// The tuning in force. Defaults for now; a Settings page, and one day a
// follower's traits, are to set it.
[[nodiscard]] const ft::TauntStyle &CurrentTauntStyle();

// Whether a taunt can be made on this runtime at all: the selector's
// layout is read on AE only (game/Addresses.h).
[[nodiscard]] bool TauntsAvailable();

// What a taunt by `taunter` could do to `enemy` (ActorView::taunt).
[[nodiscard]] ft::ActorView::TauntSight ReadTauntSight(RE::Actor *taunter, RE::Actor *enemy);

// What the snapshot saw of the fight, kept for the dispatch in the same
// tick, which plans the taunt from it at the rule's target.
void NoteTauntSight(std::uint32_t taunterId, std::span<const ft::ActorView> allies,
                    std::span<const ft::ActorView> enemies, float reach);

// Turn the enemies a taunt at `target` would (core/Taunt.h: the taunter
// themself, one enemy, or one of the party to guard) onto `taunter`, now.
// Performed when at least one was turned; NoTarget when none could be by
// the time of the dispatch.
[[nodiscard]] ActionResult RequestTaunt(RE::Actor *taunter, ft::ActorId target, int ruleIndex,
                                        std::string_view ruleName);

// Each tick: watch each turned enemy through its hold and a little after,
// let one go early whose taunter is down or far, and log how it went.
void TickTaunts(double now);

// Forget everything: a game load. The handles mean nothing in it.
void ResetTaunts();

} // namespace ft::game
