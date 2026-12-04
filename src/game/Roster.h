#pragma once
// The roster: who the mod manages. Opt-in -- by default nobody is.
//
// A follower is added (or taken off) by looking at them and pressing the
// roster hotkey (FollowerTactics.ini, `[Roster] hotkey`), or taken off from
// the panel's Managed page. Everything the mod does to a follower -- the
// tactics tick and their page, pins and bans, combat style tuning, the AI's
// varied scoring, training -- asks the roster first. Who counts as an ally
// in a rule's snapshot does NOT: an unmanaged follower is still on the
// player's side, and a managed healer may still heal them.
//
// A unique NPC is filed under the same key as their tactics record
// (game/Profiles.h, IdentifyFollower: "Skyrim.esm-A2C8E"); one that is not
// unique under their placed reference ("Skyrim.esm-1A2B3#ref", or
// "ref-FF001234" for one placed at runtime), so two of one base are two
// entries. Keys are plugin-relative strings, never raw FormIDs: they
// survive a load order change, a missing plugin leaves an entry that
// matches nobody, and the roster rolls back with the save (co-save
// record ROST). Taking someone off puts their record's combat style back
// at once (game/CombatStyles.h, ReleaseCombatStyle).
//
// A save made before the roster existed has no ROST record. It loads in
// legacy mode: everyone the old build managed is managed, and each follower
// the tick sees is written into the roster, so the first save made with this
// build carries them and from then on the roster is opt-in as usual.
//
// `[Roster] manageAll = true` in the ini turns the roster off: everyone is
// managed, as before it existed.

#include "core/Roster.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace RE
{
class Actor;
}

namespace ft::game
{

// Game thread: works out the actor's key if it is not cached yet, and in
// legacy mode adopts them.
[[nodiscard]] bool IsOnRoster(RE::Actor *actor);

// Any thread (the AI's score, the equip detour): the cache only. An actor
// the game thread has not looked at yet reads as not on the roster, which
// is the engine's own behaviour -- a tick later the answer is right.
[[nodiscard]] bool IsOnRosterCached(std::uint32_t referenceId);

// Game thread. Add or take off; true when it changed anything.
bool AddToRoster(RE::Actor *actor);
bool RemoveFromRoster(RE::Actor *actor);
// Any thread (the panel): by key, as listed below.
bool RemoveFromRosterByKey(const std::string &key);

using RosterEntry = ft::RosterEntry; // core/Roster.h
// Any thread: who is on it, in name order.
[[nodiscard]] std::vector<RosterEntry> RosterEntries();
// Any thread: the reference the game thread last saw under this key, 0 if none.
[[nodiscard]] std::uint32_t RosterReferenceOf(const std::string &key);

// The co-save (game/Profiles.cpp).
//
// Save: PackRoster is the ROST record, always written; PackRosterPending
// the ROSP record, written while it is not empty. Neither changes state:
// RosterSaved, called once ROST is written, is what ends legacy mode, so a
// failed write leaves it on.
//
// Load: the two records' payloads, null for one absent. A save with no
// ROST that the old build ran on (usedBefore) loads in legacy mode, seeded
// with `legacyKeys` -- the keys of every follower the old build kept
// anything for, near or away: their tactics records and the training
// ledger's references. Those stay pending, across saves, until each is seen
// and adopted or taken off. Legacy mode itself -- adopting any teammate,
// for those the old build managed with nothing saved -- lasts until the
// first save that writes ROST. A save the mod never ran on starts empty.
[[nodiscard]] std::string PackRoster();
[[nodiscard]] std::string PackRosterPending();
void RosterSaved();
void LoadRoster(const std::string *payload, const std::string *pendingPayload, bool usedBefore,
                const std::vector<std::string> &legacyKeys);
void RevertRoster();

// The hotkey as the panel names it: "K", or "0x57" for a key without a
// letter; empty for none, or when the roster is off.
[[nodiscard]] std::string RosterHotkeyName();
// Legacy mode is on: followers with you are adopted until the next save.
[[nodiscard]] bool RosterLegacy();
// Followers from before the roster still to be adopted when next seen,
// and the panel's button to stop waiting for them (one dismissed for good).
[[nodiscard]] std::size_t RosterPendingCount();
void ForgetRosterPending();
// Whether the roster is off (`manageAll`): everyone managed.
[[nodiscard]] bool RosterBypassed();

// The ini's `[Roster]`, and the hotkey: once, at data loaded.
void InstallRoster();

} // namespace ft::game
