---
layout: "default"
title: "Getting started"
permalink: "/getting-started/"
nav_order: 1
has_toc: false
---

# Getting started

## Install

One DLL runs on **Special Edition 1.5.97** and every **Anniversary Edition** build, 1.6.317 through the current 1.7.104; the Address Library resolves each runtime. VR is not supported. Development and in-game verification use 1.5.97, 1.6.1170 and 1.7.104.

The following dependencies are required; install versions matching your Skyrim runtime:

- [SKSE64](https://www.nexusmods.com/skyrimspecialedition/mods/30379)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352)

Install normally via your preferred mod manager (e.g. [MO2](https://www.nexusmods.com/skyrimspecialedition/mods/6194)).

## Compatibility

Compatible with vanilla followers (including Serana, who is highly custom), as well as most follower management systems, such as [Simple Follower Framework](https://www.nexusmods.com/skyrimspecialedition/mods/174017).

Some heavily scripted followers, like Megara from [Katana - Journey in the Shadows](https://www.nexusmods.com/skyrimspecialedition/mods/69622), may actively fight against some features, such as weapon [pinning]({{ '/equip-states/' | relative_url }}#pinned). Other features, drinking potions via tactics, work fine.

## Uninstall

Leave combat, save, and uninstall normally.

## Interface

To bring up the interface, open the SKSE Menu (default key <kbd>F1</kbd>) and select `Follower Tactics`.

![Interface]({{ "/assets/img/panel/settings.png" | relative_url }}){: .screenshot loading="lazy"}

Use <kbd>A</kbd> / <kbd>D</kbd> to move across tabs. <kbd>S</kbd> moves keyboard navigation to the category chips; <kbd>W</kbd> returns it to the tabs. The row receiving keyboard input is highlighted more strongly. These shortcuts pause while you are editing a field.

On a tab with a `Filter` box, <kbd>Space</kbd> puts the cursor in the box. <kbd>Esc</kbd> clears the filter and leaves the box; pressing it again closes the menu. Closing the menu clears all filters.

The follower list shows nearby followers. An already-open page for a follower who has moved away displays `Follower is not nearby.` until they return.

The player and followers start with no [tactics]({{ '/tactics/' | relative_url }}). Add combat rules on the `Tactics` tab and out-of-combat rules on `Idle Tactics`. Nothing changes until you add a rule. [Follower training]({{ '/training/' | relative_url }}) is enabled by default and begins when an eligible follower uses a skill.

## Choosing who is managed

By default the mod manages nobody. Look at a follower and press <kbd>K</kbd> to add them; a notification confirms it. Press <kbd>K</kbd> on them again to take them off. Only managed followers get tactics, pins and bans, combat style tuning, varied AI choices and training; everyone else is left to the game and to their own mod's scripts. Unmanaged followers still count as allies in your rules.

The `Managed followers` page in the panel lists everyone on the roster, nearby or away, with a `Remove` button for each. A follower you take off keeps what they already learned through training but learns nothing more until you add them again.

The roster is saved with your game. A save made with an earlier version keeps every follower the mod managed in it: those with you are added when you load it, and those waiting elsewhere the next time they follow you. If one of them will never come back, `Stop waiting for them` on the `Managed followers` page forgets them.

Change the key, turn on an "Are you sure?" box, or turn the roster off (everyone managed, as before) in `Data\SKSE\Plugins\FollowerTactics.ini`:

```ini
[Roster]
hotkey = 0x25     ; a DirectInput scan code: 0x25 is K, 0x22 is G; 0 for none
confirm = false
manageAll = false
```

## Saving your changes

Both tactics lists, their enable / disable switches, pins, bans, Settings choices, combat-style adjustments, and follower training records are saved when you save the game, including quicksaves and autosaves. There is no separate save button for the mod.

Loading an earlier save restores the choices saved with it. Closing the panel does not save changes, and quitting without saving loses them. These choices belong to each game save; they are not shared across characters or new games.

## Reporting problems

Please [open an issue on GitHub](https://github.com/Whocares66-Dev/SkyrimFollowerTactics/issues) or [file a bug on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/192531?tab=bugs). Describe what happened, what you expected, and how to reproduce it. Include your Skyrim and Follower Tactics versions and the relevant logs.

The log is `Documents\My Games\Skyrim Special Edition\SKSE\FollowerTactics.log`. `FollowerTactics.events.jsonl` beside it records what tactics did, one event per line. Earlier sessions are kept in `SKSE\FollowerTactics\`.

For more detail, create `Data\SKSE\Plugins\FollowerTactics.ini`:

```ini
[Log]
level = debug
```
