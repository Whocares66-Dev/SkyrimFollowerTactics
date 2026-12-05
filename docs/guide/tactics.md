---
layout: "default"
title: "Tactics"
permalink: "/tactics/"
nav_order: 10
has_toc: false
---

# Tactics

Tactics are condition-action rules, evaluated every 0.5s (a "tick") for the player and followers for which they are enabled.

![Tactics]({{ "/assets/img/panel/tactics.png" | relative_url }}){: .screenshot loading="lazy"}

The list is evaluated top-down. When a [**condition**](#conditions) is met, the corresponding [**actions**](#actions) are tried. If none can be executed, evaluation moves to the next rule in the same tick. See [Unavailable](#unavailable).

The **Tactics** tab runs in combat, including `Combat start` and `Combat end` rules. **Idle Tactics** runs out of combat. Each character has both lists; add a rule to both if you want it in both.

## Player tactics

The player's page has the same rule editor. Use it to drink potions, cast spells, use powers and shouts, or change equipment automatically.

The player aims their own spells and blows. `Attack` is not offered; `Power Attack`, `Bash`, and `Power Bash` are. Equip actions last until you or another rule replace the item; they do not pin it.

Automatic casts use your hands and normal casting animations. Tactics pause during dialogue, while mounted, swimming, using furniture, knocked down, in a kill move or beast form, or when fighting controls are disabled.

## Idle Tactics

Use **Idle Tactics** to maintain buffs, heal after a fight, cure diseases, or change equipment out of combat.

![Idle tactics]({{ "/assets/img/panel/idle_tactics.png" | relative_url }}){: .screenshot loading="lazy"}

For example, `IF Self: Any THEN Self: Cast Oakflesh` recasts the spell when its effect expires. Use `Self: Diseased` to trigger a cure, or a health percentage condition to heal.

Combat-only choices are omitted: enemy conditions and targets, `Combat start`, `Combat end`, `Hit by`, `Fleeing`, `Attacker`, attacks, and bashes.

`Combat end` actions finish before idle rules begin. When combat starts, any remaining actions in the idle sequence are dropped.

## Conditions

To set a condition, first select a **target** by clicking on the condition cell:

![Condition target]({{ "/assets/img/panel/condition_target.png" | relative_url }}){: .screenshot loading="lazy"}

- `Self` is the character whose tactics you are editing.
- `Player` is the player.
- `Follower` is a specific follower, chosen by name.
- `Ally` is another party member: the player or a follower. In the player's rules, it means a follower.
- `Enemy` is any NPC hostile to the player.
- `Corpse` is a dead body in the area.

Then select a condition:

![Condition combat]({{ "/assets/img/panel/condition_combat.png" | relative_url }}){: .screenshot loading="lazy"}

### Conditions explained

Most conditions are self-explanatory. A few are worth highlighting.

`Combat start` is checked the first tick after combat begins. `Combat start` rules are checked first, before other rules. If there are multiple `Combat start` rules, their actions are concatenated in rule order.

`Combat end` is checked the first tick after combat ends, before idle rules. If there are multiple `Combat end` rules, their actions are concatenated in rule order.

`Attacks with` is the kind of attack the target uses (e.g. Melee or Magic, Fire or Frost).

`Hit by` is the kind of attack the target is being hit by.

`Armor` is shown as percent of damage reduction, rather than absolute values.

`Effect` is met while the named effect is active on the target, whatever applied it. The list offers lasting effects available from the whole party's potions, food, spells, scrolls, powers, and shouts, including toggle powers. Negate it to act while the effect is absent.

`Rallied`, `Calmed`, `Feared`, and `Frenzied` detect active illusion influences on the target. For example, use a negated `Calmed` condition to avoid trying to calm an already calmed enemy.

`Time` checks the part of the day: `Morning`, `Afternoon`, `Evening`, or `Night`. It is offered in idle tactics. The day is divided by the sun as the game's climate times it: morning from sunrise to noon, afternoon until sunset begins, evening through sunset, and night after it. In the unmodified game that is 5:30, 12:00, 16:00, and 20:30; weather mods may move sunrise and sunset. Hover over a part of the day to see its hours in your game.

`Location` checks where the target is: home, interior or exterior, a hold, or a type of building, camp, dungeon, ruin, or settlement. It is offered in idle tactics; for example, use `Self: Location → Home` to change equipment at home. `Dungeon → Any` requires an enclosed dungeon site, including caves such as Blackreach that the game builds from exterior cells. Outdoor sites are under `Camp`, including Bandit camp and Giant camp. A shared site such as Embershard is a Bandit hideout inside and a Bandit camp outside. Ordinary houses and inns remain buildings. Reviewed location corrections supplement the game’s tags; a dungeon or mine filed under a town does not inherit the settlement. Existing Bandit camp, Forsworn camp, Giant camp, Riekling camp and Spriggan grove rules now match outdoors only; choose their Dungeon counterparts for interiors.

`Weather` checks the weather over the target: `Pleasant`, `Cloudy`, `Rain`, `Snow`, or `Ash`. It is offered in idle tactics, and only outdoors: indoors none of them is met, whatever the weather outside. Caves the game builds as outdoor spaces, such as Blackreach and Darkwater Pass, count as indoors here. `Pleasant` includes partly cloudy days; `Cloudy` is fog and overcast; `Rain`, `Snow`, and `Ash` are met while precipitation is falling. `Ash` means Solstheim's ash storm (`DLC02VolcanicAshStorm01`), which counts as Ash instead of Snow. Solstheim's other hazy ash weathers remain Cloudy.

`Self` → `Brightness` → `Dark` or `Bright` is offered in idle tactics. For example, use `Self: Dark` to cast Candlelight. In interiors and enclosed cave worldspaces, Dark means the light reaching the character is below the game's torch threshold (normally 40). Outdoors it uses sky ambient light, with different day and night thresholds. These settings are read live, so changes from mods are followed. Display brightness and post-processing do not determine the condition.

`Enemy` → `Rank` → `Boss`, just after `Type`, selects powerful enemies such as dragons, dragon priests, Harkon, Miraak, and enemies the game marks as a location's boss. An action aimed at `Enemy` targets the matching boss. This classification is automatic and has no settings.

`Weapon` → `Bound` → `Active` means a conjured weapon is in either hand; `None` means neither hand holds one.

`Arrows` → `None` / `Available` checks whether the character carries arrows or bolts, whether equipped or not. It is offered for `Self`.

`Bleeding` means an active bleeding damage effect; `Bleeding out` means the character is down. `Burning`, `Frostbitten`, and `Shocked` detect damage affecting the target, not a cloak they wear.

`Weapon` → `Charge needed` is met when an enchanted weapon in hand has three or fewer uses left.

### Negation

A condition can be negated by checking the `NOT` column.

![Condition not]({{ "/assets/img/panel/condition_not.png" | relative_url }}){: .screenshot loading="lazy"}

Negation applies to each target the condition looks at. `Enemy` `NOT` `Type: Undead` matches an enemy that is not undead, and an action aimed at `Enemy` goes at that one. When several match, the nearest is picked. To express "no enemy is undead", order the rules instead: the rule for the undead first, a catch-all below it.

`Any`, `Combat start`, `Combat end`, the group extremes (e.g. `Health lowest`), and `Corpse: None` cannot be negated.

## Actions

Actions, like [conditions](#conditions), first require a target:

![Action target]({{ "/assets/img/panel/action_target.png" | relative_url }}){: .screenshot loading="lazy"}

`Ally`, `Enemy`, and `Corpse` are the one the condition matched. `Enemy` under a condition not about an enemy is whoever the character is fighting, or else the nearest enemy. `Attacker` is whoever last hit the condition's target.

Then an action:

![Action enemy attack]({{ "/assets/img/panel/action_enemy_attack.png" | relative_url }}){: .screenshot loading="lazy"}

**Actions are contextual**. A follower without [potions]({{ '/inventory/' | relative_url }}#potions) in their inventory will not see a `Potion` action. A [spell]({{ '/magic/' | relative_url }}) that targets `Self` will not show up under `Cast` for `Enemy`.

Long menus are grouped: spells and scrolls by magic school, weapons by type, with shields among them, and armor by the part of the body its `Unequip` names. Anything that fits no group is under `Other`. Short lists, lists that would all fall under one group, powers, shouts, and arrows remain flat lists.

**Actions respect gameplay rules**. A follower who doesn't meet the skill requirement to cast a spell cannot equip it. Per the base game, this limitation does not apply to the player.

**Equip actions [pin]({{ '/equip-states/' | relative_url }}#pinned) while their rule's condition holds**. An action that equips e.g. a Steel Sword in the right hand prevents the AI from equipping something else there. When the condition no longer holds, the pin is released: the sword stays equipped until the AI, another rule, or one of your own pins replaces it. `Unequip` likewise keeps the hand or slot empty while its condition holds.

**Rules override [equipment settings]({{ '/equip-states/' | relative_url }})**. Combat rules take precedence over idle rules, and idle rules over your own [pins]({{ '/equip-states/' | relative_url }}#pinned) and [bans]({{ '/equip-states/' | relative_url }}#banned). Each comes back when the rule over it no longer applies.

**`Combat start` equips last the whole fight; `Combat end` equips stay**, like pins you make yourself.

Player equip actions are ordinary equips and never create pins.

## Actions explained

Most actions are self-explanatory. A few are worth highlighting.

The `Any buff` action for `Potion` picks a random potion that adds or improves a buff, e.g. Fortify Conjuration. An alchemy effect already active at equal or greater magnitude does not count as an improvement.

A named potion or food is skipped while its effects would add nothing, including when its lasting effects are already covered by alchemy of equal or greater strength. Items whose effects cannot apply to the character are skipped too.

Spells, scrolls, powers, and shouts check whether their effects can apply to the target. A lasting cast waits while that spell is already active there; dual casting does not replace its own single cast, and a scroll and a spell are checked separately. Area effects consider only targets within each effect's reach. Reanimation checks whether the particular corpse can be raised, including its level and the caster's perks.

`Staff` casts a staff carried by the player or follower. It borrows a hand for the cast and restores what that hand held afterward. The staff needs enough charge for a cast; it uses that charge instead of magicka. Sustained staff casts, such as a Staff of Flames, use the same duration as concentration spells: three seconds by default.

For potions, food, and ingredients, `Strongest` and `Weakest` choose by effect. `Weakest` keeps stronger items in reserve: if the weakest item's effect is already covered, it waits instead of consuming a stronger one. `Strongest` can replace a weaker active effect.

![Action any buff]({{ "/assets/img/panel/action_any_buff.png" | relative_url }}){: .screenshot loading="lazy"}

`Give potion` hands one of the character's own potions to the player, the matched ally, or a named follower, chosen the same ways as drinking: `Strongest` or `Weakest` by effect, or a potion by name. The recipient takes it at once; the drinking animation and equip are skipped, so animated-potion mods do not interrupt the player mid-fight. In a fight, a recipient further away, up to 1536 units (about 21 m), is walked over to: the follower keeps fighting on the way and hands the potion over on arrival, and gives up when the walk takes too long for the distance (4 to 12 seconds), when they stop getting closer, or as soon as it is no longer needed; after giving up they fight on for a few seconds before trying again, and after three failed walks in a row to the same person they give that person potions only by hand for 20 seconds. Being staggered or knocked down does not count against the walk. Only one follower sees to a person at a time: while one is walking over, or just after one has handed a potion over, another follower's give to them waits (*someone else is seeing to them*) and their next rule is tried, unless they are much nearer than the one walking, in which case they take it over. `Settings` → `Combat AI` sets the furthest walk, the longest walk, the pause after a failed walk, and how many failed walks are allowed. While they walk, their other rules wait, so nothing lower in the list interrupts the walk; the game's own AI can still slow it (blocking, drinking a potion of their own). Rules are tried top to bottom, so put the give rule above the rules it should win over: under the follower's own emergency rules (their own healing), above attacks and buffs. Turn this off with `Settings` → `Walk over to give potions`; then, and out of a fight, the recipient must be within 256 units (about 3.5 m), and when they are further away the rule waits and the next rule is tried. A lasting potion is not given to someone who already has that effect at least as strong. No potion is given to someone who is bleeding out (*they are bleeding out: a potion is not for the fallen*): it is for the hurt, not the fallen, and a recipient who goes down on the way is not walked to any further. Nor is one given to someone a member of the party is casting a healing spell at (*someone is casting a heal at them*), whether by a rule or by the game's own AI. For example, `IF Player: Health < 40% THEN Player: Give potion → Strongest → Restore Health`, or `IF Ally: Health < 50% THEN Ally: Give potion → Strongest → Restore Health`.

`Help up` raises an ally who is bleeding out, when they are within a step or two (200 units, about 3 m); a follower does not run over to them, and further away the rule waits (*too far away to help them up*). The helper has to stay by them for a moment (1.5 seconds) without being staggered, knocked down or pushed away, fighting on all the while beside them; being knocked about starts that moment again, and after 4 seconds without one the attempt is given up and the helper fights on for 5 seconds before trying again (*catching breath after a failed attempt*). It is not a full heal: the one raised stands with 30% of their health (or, for a character whose own record says they stand up with more, that), which is less than a healing spell or a potion gives. A raise costs the helper 30% of their stamina, so a follower without it waits (*too tired to help them up*). Each ally is raised this way once a fight (*already helped up once this fight*). Only one follower raises an ally at a time, and nobody does while someone casts a healing spell at them, which stands them up as well. A notice says who raised whom. There is no animation yet: the helper simply stays by them. For example, `IF Ally: Status → Bleeding out THEN Ally: Help up`. `Run to help up` is the same from further away: in a fight, up to the furthest walk set for giving potions (1536 units by default), the follower is drawn over to the fallen while fighting on, as when walking over to give a potion, and helps them up on arrival; when the follower stops getting closer or the walk takes too long, they give up and rest as after any failed attempt (*could not get to them*). Give it to a follower who should leave their place for a fallen friend, and plain `Help up` to one who should hold theirs.

`Taunt` draws the enemies near onto the follower, the way a tank holds a fight: under Self, in a fight. Up to two enemies within about 800 units (12 m) who can see them and are not already on them turn to them, those attacking someone else of the party first, then the nearest. It is a nudge, not an order: each enemy goes for the follower as if it had chosen them itself, for 5 seconds, and then chooses again by itself, so a tank who stays close keeps them and one who walks away loses them. If the follower goes down or ends up far away, the enemies choose again at once. A taunt costs 20% of the follower's stamina (*too tired to taunt*) and can be used again after 20 seconds. When every enemy near is already on them, the rule waits (*every enemy near is on them already*), and so it does with nobody near (*no enemy near enough to taunt*), or only enemies out of sight or held by a quest script (*no enemy near who could be turned*). While the hold lasts the follower glows red, a light and nothing more; there is no shout or animation yet. For example, `IF Ally: Attacked by Melee THEN Self: Taunt`.

The THEN target says whom the taunt is for. `Self` draws the enemies around, as above. `Enemy` or `Attacker` draws that one enemy alone: `IF Enemy: Attacking Player THEN Enemy: Taunt` takes exactly the one on you. `Ally`, `Player` or a named follower guards them: only the enemies on them, or on whoever of the party is helping them up, are drawn, and when there are none the rule waits (*no enemy near is on the one to guard*). That makes a chain for a fallen friend: one follower has `IF Ally: Bleeding out THEN Ally: Run to help up`, another `IF Ally: Bleeding out THEN Ally: Taunt`, and the second draws off whoever goes for the first while they kneel. Anniversary Edition only for now.

The `Charge` action for enchanted weapons has two policies. `Strongest` picks the largest gem that doesn't overfill the weapon, or the smallest carried if every gem would. `Weakest` picks the smallest gem carried, even if it overfills.

![Action charge soul gem]({{ "/assets/img/panel/action_charge_soul_gem.png" | relative_url }}){: .screenshot loading="lazy"}

`Unequip` takes off what is currently worn in the chosen hand, or for armor the chosen part of the body, whether pinned or not. The follower's AI can equip something there again afterward. For weapons and spells, `Unequip` offers `All`, `Right` and `Left`, `All` being both hands. Armor's parts are `All`, `Head`, `Body`, `Hands`, `Feet`, `Amulet`, `Ring`, `Cloak` and `Backpack`; `Head` covers helmets, hoods, masks and circlets alike. `Cloak` is slot 46 and `Backpack` slot 47, the slots the Anniversary Edition's cloaks and backpacks use, and most cloak mods use 46 too. `All` leaves a shield on: it is unequipped from the left hand under `Weapon`. Armor on a slot a mod adds comes off only with `All`.

### Dual casting and power bashing

Under `Settings` → `Requirements`, two switches control whether followers need perks for these actions:

- `Require Dual Casting perks`: requires the spell school's Dual Casting perk for `Dual Cast`.
- `Require Power Bash perk`: requires the Block tree's Power Bash perk for `Power Bash`.

Both switches are **off by default**, so followers can use these actions without the corresponding perks. Turning a requirement on hides the action for followers who lack the perk and makes existing actions that require it [unavailable](#unavailable).

A follower is never offered a spell above their skill in its school: their own AI would never cast it, so a rule or a pin on it would leave them doing nothing.

![Requirements settings]({{ "/assets/img/panel/settings_requirements.png" | relative_url }}){: .screenshot loading="lazy"}

These switches apply to all followers and are [saved with the game]({{ '/getting-started/' | relative_url }}#saving-your-changes).

The player always needs the corresponding perks for `Dual Cast` and `Power Bash`, regardless of these switches, and can cast any spell they know at any skill.

### Multiple Actions

More than one action is allowed for a rule.

![Action multiple]({{ "/assets/img/panel/action_multiple.png" | relative_url }}){: .screenshot loading="lazy"}

Actions are taken in order, one per tick. A rule with 4 actions will occupy the next 4 ticks, unless an action is skipped because it cannot be executed, in which case the next action is tried in the same tick.

### Cooldowns

An action that fires goes on cooldown for its target: about 3s for potions, food, poisons, and soul gems; 2s for casts, shouts, and attacks; 1s for equips. The same action on the same target is blocked meanwhile, whichever rule asks. Cooldowns reset when combat starts.

## Enabling / Disabling

### Whole party

`Enable tactics for party` in `Settings` controls both lists for the player and all followers.

![Settings]({{ "/assets/img/panel/settings.png" | relative_url }}){: .screenshot loading="lazy"}

### Per character

The `Enabled` switch controls the current list for that character. Combat and idle tactics can be enabled independently.

![Tactics char disabled]({{ "/assets/img/panel/tactics_char_disabled.png" | relative_url }}){: .screenshot loading="lazy"}

Clicking the `On` header toggles all rules in the current list.

![Tactics disable all]({{ "/assets/img/panel/tactics_disable_all.png" | relative_url }}){: .screenshot loading="lazy"}

This is useful for testing a particular rule, for example.

### Per tactic

A rule can be also be individually toggled on / off. Disabled rules are not considered during evaluation.

![Tactic disabled]({{ "/assets/img/panel/tactic_disabled.png" | relative_url }}){: .screenshot loading="lazy"}

### Unavailable

A rule whose [condition](#conditions) or [action](#actions) is invalid is unavailable. For example, a condition set for a follower who has been dismissed, or an action to drink a [potion]({{ '/inventory/' | relative_url }}#potions) that's no longer in the inventory.

![Tactic unavailable]({{ "/assets/img/panel/tactic_unavailable.png" | relative_url }}){: .screenshot loading="lazy"}

If there are multiple actions for a rule, the rule is unavailable if **all** actions are invalid. If only some actions are invalid, the invalid ones are skipped.

An action that cannot be done at the moment is also greyed, and its hover says why: not enough magicka for the spell, a shout still recovering, a greater power already used today, an action used too recently. This is read when the page is built, so it shows the state at the moment the panel was opened. An action that is simply already in effect, a buff still running or nothing to unequip, is not greyed: that is what the rule waits on.

Temporarily unavailable rules remain editable. You can change their conditions and actions without waiting for magicka or cooldowns to recover. Powers have their own availability checks and do not wait for shout recovery.

## Reordering rules

Rules run from top to bottom, so put higher-priority rules first. Drag a rule by its number and drop it at the insertion line, or use the arrows in the **Order** column to move it one place.

![Dragging a tactic to a new position]({{ "/assets/img/panel/tactic_drag_and_drop.png" | relative_url }}){: .screenshot loading="lazy"}
