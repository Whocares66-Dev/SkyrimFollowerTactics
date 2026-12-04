# The roster: who the mod manages

Built 2026-12-02. Follower Tactics manages a follower only once the player has put them on the roster: look at them and press the hotkey (`K` by default), and press it again to take them off. The Managed followers page lists the roster with a Remove button per row. Nobody is on it until added, so a follower driven by their own mod's scripts or by another framework is left to them. `manageAll = true` in the ini's `[Roster]` turns the roster off, and everyone is managed as before it existed.

The code is `src/core/Roster.*` (`RosterBook`: every decision, no Skyrim, tested in `tests/test_roster.cpp`) and `src/game/Roster.*` (keys, the cache and its lock, the hotkey, the records' callbacks).

## What it gates, and what it does not

One question, `IsOnRoster`, is asked at each door the mod acts through:

| Where | What an unmanaged follower is spared |
|---|---|
| `IsManagedFollower`, `src/game/Tactics.cpp` | rules, their page in the panel, pins and bans |
| `FollowerScore`, `SelfDamageMayEquip`, `src/game/AiScore.cpp` | our say in the combat AI's weapon and spell scores |
| `ShadowedEntry`, `Refused`, `src/game/Pins.cpp` | the pin book's hold on what they wear |
| `ReleaseCombatStyle`, `src/game/CombatStyles.cpp` | the tuned copy of their combat style: only the tick's managed followers are lent one, and one taken off has the record's style back at once |
| `Tick`, `OnSkillUse`, `src/progression/game/Service.cpp` | training: enrolment and skill XP |

Who counts as an **ally** is not gated. A rule's snapshot still lists every follower of the party (`CollectPartyFollowers`), so a managed healer still heals an unmanaged one. Being off the roster means the mod leaves them alone, not that they leave the party.

The AI's score and the equip detour run off the game thread, where records cannot be read. They ask `IsOnRosterCached`, which reads the reference-to-key cache only. A follower the game thread has not looked at yet reads as not on the roster, which is the engine's own behaviour, and the next tick sets the cache. After a load that is the first half-second.

## Who is who: the key

A roster entry is a key that survives a load-order change, never a raw FormID:

- A **unique** NPC (Lydia) has the key their tactics record has (`dev/PROFILES.md`): the plugin and the base record's id, `Skyrim.esm-A2C8E`.
- One that is **not unique** (a hireling from a template many share) has their placed reference, `Skyrim.esm-1A2B3#ref`, so adding one does not add every actor of that base. A reference made at runtime has `ref-FF001234`, which is good in the save it came from.

The cache holds each reference's key with the base it was worked out from. A runtime reference's FormID is handed to another actor later in a session, and a key whose base no longer matches is worked out again.

## Saves from before the roster

The co-save carries two records (`src/core/CoSave.h`):

- `ROST`: the roster, a key and a display name per follower, length-prefixed. Always written, empty or not, because its absence is what marks a save from before the roster.
- `ROSP`: keys still **pending** from such a save, length-prefixed. Written only while there are any.

A save with records of ours but no `ROST` loads in **legacy mode**. The old build managed everyone, so:

1. Every follower seen with the player is adopted, until the first save that writes `ROST`. Legacy mode ends only once that write has succeeded (`RosterSaved`); a failed write leaves it on, and the save loads in it again.
2. The keys of everyone the old build kept anything for are pending: their tactics records' keys and the training ledger's references. Each is adopted the next time they are seen as a follower, across any number of saves, near or away when the save was made.

Taking someone off is final. Neither legacy mode nor a pending key brings them back. A save the mod never ran on starts with nobody managed and nothing pending. The player's own tactics record is never pending: the player is never a follower. The panel's *Stop waiting for them* drops every pending key, for a follower dismissed for good.

### One follower, several keys

The old build may have kept one follower under more than one key: a unique follower's tactics record under the base, their training under the reference. So every add and remove strikes **all** of a follower's keys off the pending list, or a key left behind would adopt them again the next time they follow:

- The hotkey's add and remove pass every key the game works out for the actor (`LegacyCandidates`).
- The panel's Remove knows only the roster key. The book is told a follower's other keys the first time the game works out their key in a session (`RosterBook::Learn`) and strikes those too. Held for the session, never saved; while the follower is on the book, their other keys are struck off the pending list at once.

Until 2026-12-04, an add struck only the roster key. A follower added with the hotkey while away, then taken off from the panel after a save, was adopted back by their training key when they next followed. Found in review; covered by two cases in `tests/test_roster.cpp`.

## Threads

The book and the cache are behind one `std::shared_mutex`. Reads share it; the AI's threads read on every rescore. Adoption reads the game first, outside the lock, then decides again under the exclusive lock: the panel's thread may have taken the follower off, or a save ended legacy mode, in between. A removal gives the combat style back through an SKSE task, on the game thread (`ReleaseCombatStyle`). The panel's HUD notice goes the same way.

## Verified

Seen in play 2026-12-02 on Skyrim 1.6.1170, in a large load order, on the build just before the book moved into `src/core` (the same logic):

- the hotkey adds and takes off, with its notification; the Managed followers page, nearby and away, and its Remove;
- legacy mode from saves made with v0.5.2: a follower with the player adopted (save B1), and one waiting in Whiterun with the player in Riften adopted when they next followed, their rule intact, after a save and a load in between (save B2);
- a follower taken off has their record's combat style back 17 ms later.

Not yet seen in play: the confirmation box (`confirm = true`); `manageAll = true`; that the AI score, pins and training skip an unmanaged follower; and the 2026-12-04 fix above, which is tested only in `tests/test_roster.cpp`.
