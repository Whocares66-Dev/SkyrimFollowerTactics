#pragma once
// Drawing a follower somewhere in a fight without taking them out of it.
//
// A combat controller keeps a list of combat areas; the one it is in decides
// what it may chase, and an actor outside its area is walked back into it
// by the combat AI itself -- what keeps a guard at a post, and what a Hold
// Position package does (an area at priority 3; the controller's default
// is at 1). An area of the engine's own kind (CombatAreaReference) can be
// centred on a reference and follow it, re-centred every quarter second.
// Put on a follower's controller around someone, it walks the follower to
// them while they go on fighting -- blocking, swinging at what is in the
// way -- which no package can do (a package that moves them is a package
// that takes them out of the fight: IgnoreCombat, dev/MAGIC.md).
//
// The idea, and the layout below, were first worked out by Fight With Me
// (fatalCMD, github.com/fatalCMD/fight-with-me), which keeps companions in
// a healer's circle this way. This is our own implementation of the same
// engine mechanism; no code of theirs is used.
//
// The area is built by hand, field by field, as the engine's constructor
// builds one, since the constructor is not called. The layout is confirmed
// against the controller's own default area before the first one is made,
// and nothing is made if it does not match: Available() says so, and the
// give rule then waits for the follower to be close, as it did before.

namespace RE
{
class Actor;
class TESObjectREFR;
} // namespace RE

namespace ft::game
{

// Whether areas can be made at all on this runtime: the vtables were found
// and the engine's count of live NiRefObjects, which an area is, located.
[[nodiscard]] bool CombatAreasAvailable();

// Draw `actor` to within `radius` of `centre`: our area on their combat
// controller, made the first time and re-centred and re-enabled after that.
// False when nothing could be put there: no combat controller (they are
// not fighting), the layout not confirmed yet or not matching.
bool DrawInCombat(RE::Actor *actor, RE::TESObjectREFR *centre, float radius);

// Let them go: our area on their controller, if any, disabled. The
// controller owns it and frees it with itself.
void ReleaseDraw(RE::Actor *actor);

} // namespace ft::game
