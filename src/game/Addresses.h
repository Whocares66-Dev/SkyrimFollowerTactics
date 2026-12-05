#pragma once

// Every address the plugin takes from the game's executable, in one place:
// what CommonLib does not map, as the Address Library ID pair (Special
// Edition, Anniversary Edition) and the vtable slots read by hand. The SE
// and AE databases are separately numbered, so each pair is two different
// numbers for one function. dev/VERSIONS.md is the row for each: what it
// is, what uses it, how it was found on each line and how far it was
// checked. A new one gets a row there and a name here; nothing names a
// bare REL::ID anywhere else.
//
// Read on 1.6.1170 (AE) and 1.5.97 (SE) with tools/disasm.py, matched
// across the line by shape and by callers.

#include "RE/Skyrim.h"
#include "REL/Relocation.h"
#include "SKSE/Version.h"

#include <cstddef>
#include <cstdint>

namespace ft::game::addr
{

// CombatController's add-an-area: appends to the controller's list of
// combat areas and takes one reference, with no lock. What the engine
// calls after building a Hold Position area (33259 on AE) and the
// controller's default one (33214); CombatArea.cpp adds ours through it.
// Read on 1.6.1170 only (2026-12-04): SE's ID is not known yet, so it is
// 0 here and asked for on AE alone; SE appends by hand (dev/VERSIONS.md).
inline constexpr REL::RelocationID kAddCombatArea{0, 33280};

// An enemy's target selector, the engine's standard one
// (CombatTargetSelectorStandard; Taunt.cpp, dev/ACTIONS.md 10). Read on
// 1.6.1170 only (2026-12-04): its SelectTarget (slot 6, 47191) keeps its
// own pick at +18, the AI clock (AITimer::QTimer) when it chose at +28,
// and how long it holds that pick before scoring again at +2C (3 s after a
// new pick, 1 s after the same); +10 is its controller. The controller's
// UpdateTarget (33236) asks the first selector of its list whose flags
// (+20) have bit 0 and not bit 1, and when the answer differs from its
// target, sets it through its own SetTarget (33235). SE's layout is not
// read, so a taunt is offered on AE alone (Tactics.cpp).
inline constexpr std::ptrdiff_t kSelectorController = 0x10;
inline constexpr std::ptrdiff_t kSelectorTarget = 0x18;
inline constexpr std::ptrdiff_t kSelectorFlags = 0x20;
inline constexpr std::ptrdiff_t kSelectorChosenAt = 0x28;
inline constexpr std::ptrdiff_t kSelectorHold = 0x2C;
inline constexpr std::uint32_t kSelectorEnabled = 0x1u; // bit 0
inline constexpr std::uint32_t kSelectorSkipped = 0x2u; // bit 1

// TESPackage::CreatePackage(PACKAGE_TYPE): the engine's own factory for a
// runtime package record (dev/MAGIC.md "Forms at runtime").
inline constexpr REL::RelocationID kCreatePackage{28732, 29496};

// ActorEquipManager's three equip entries, detoured so the engine's own
// equips are refused against the pins and bans (Pins.cpp).
inline constexpr REL::RelocationID kEquipObject{37938, 38894};
inline constexpr REL::RelocationID kEquipSpell{37939, 38895};
inline constexpr REL::RelocationID kEquipShout{37941, 38897};

// ActorEquipManager::UnequipSpell(actor, spell, source) and
// UnequipShout(actor, shout), which CommonLib declares for neither: what
// the Papyrus natives Actor.UnequipSpell and Actor.UnequipShout tail-call
// after their null check (dev/COMMONLIB.md). Source 0 is the left hand, 1
// the right, 2 the voice.
inline constexpr REL::RelocationID kUnequipSpell{37947, 38903};
inline constexpr REL::RelocationID kUnequipShout{37948, 38904};

// BSInputDeviceManager's per-frame hand-off of the input queue to its
// sinks, and the offset inside it of the one call that does the handing:
// the call SKSE Menu Framework rewrites to read the keys, and that the
// panel rewrites after it so Escape can be kept from closing the menu
// (UI.cpp, dev/VERSIONS.md).
inline constexpr REL::RelocationID kInputQueueDispatch{67315, 68617};
inline constexpr std::ptrdiff_t kInputQueueDispatchCall = 0x7B;

// MagicTarget::AddTargetData::CheckAddEffect(data, args, resistance): the
// engine's test as an effect lands, which MagicTarget::AddTarget (34547 on
// AE, 33763 on SE) asks before it makes the active effect -- the effect
// record's conditions, of the target with the caster, the caster's
// dual-cast flag set around them; then, resistance above 0, the check the
// effect's archetype registers at startup: for Calm, Fear, Frenzy, Rally,
// Turn Undead and Banish a living target no higher in level than the
// magnitude the caster's perks and a dual cast make of it. CommonLib
// declares it and maps no address. Asked by the Influence snapshot
// (Effects.cpp, LandsOn); SE's is the same body with the actor's flags at
// 0x1FC for 0x204.
inline constexpr REL::RelocationID kCheckAddEffect{33741, 34525};

// CombatInventoryItem's score call: the slot replaced in each entry
// class's vtable so the AI's choice defers to the pins (dev/UNIQUE.md).
inline constexpr std::size_t kCalculateScoreSlot = 0x0C;
// CombatInventoryItem's equip check (dev/COMBAT_AI.md 4), replaced beside the
// score so a follower's self-targeting damage spell is not refused by the
// check of the caster the engine filed it under (fix of AiScore.h,
// SelfDamageMayEquip). Read on 1.6.1170 (the attack caster's 46419, the
// script caster's 45633) and 1.5.97 (44758).
inline constexpr std::size_t kCheckShouldEquipSlot = 0x0F;

// ActorMagicCaster's SetSkipCheckCast (34160 on 1.6.1170, 33379 on 1.5.97,
// the same one instruction), which the UseMagic procedure calls through the
// vtable as it starts a one-hand cast and on every update while one is under
// way: replaced so a cast through a follower's record pays its cost
// (Packages.cpp, ChargeOurCasts; dev/MAGIC.md "What a cast costs").
inline constexpr std::size_t kSetSkipCheckCastSlot = 0x13;

// --- Progression: the perk and spell views, and learning by doing -----------
// (dev/ENGINE_PERKS.md, dev/ENGINE_SPELLS.md, dev/ENGINE_SKILLS.md, read on
// 1.5.97, 1.6.1170 and 1.7.104)

// TaskQueueInterface's queued perk rank change for any actor:
// (queue, actor, perk, old rank, new rank). What Character's own
// ApplyPerksFromBase calls for each perk on the base record (0 -> its rank),
// and what the player's AddPerk calls (0 -> rank). Read on both lines; the SE
// body is an exact shape match of the AE one (tools/disasm.py --match).
inline constexpr REL::RelocationID kQueuePerkRankChange{36007, 36982};

// (inventory changes): the inventory's cached total weight marked stale (-1,
// the last value kept beside it) and, for a character, the owner's cached
// weight too. What the player's AddPerk (40770 on AE) calls after queueing
// the rank change and marking the armour stale, since a perk can change what
// things weigh; the follower's perks go through the same steps
// (progression/game/PerkView.cpp). The SE body differs only in the owner's
// field offset (0x1F8 against 0x200); the same ID on 1.7.104, an exact match.
inline constexpr REL::RelocationID kResetInventoryWeight{15897, 16137};

// A sink added to the event the queued rank change sends once it has landed
// (kQueuePerkRankChange's task, carried out by 23353 on SE and 23822 on AE,
// which apply or remove each of the perk's entries and then send it): the
// actor, the perk, and its new rank, 0 for taken off -- the same three
// fields at the same places on both lines. The engine's own registration
// for that event's static source; nothing in vanilla registers one. The
// same ID on 1.7.104.
inline constexpr REL::RelocationID kAddPerkRankChangedSink{23317, 23783};

// Character's vtable slots (the same numbers on SE and AE; VR differs and is
// not built). The engine's HasPerk for any actor is ForEachPerk with a finder
// visitor, so patching ForEachPerk changes HasPerk too.
inline constexpr std::size_t kForEachPerkSlot = 0xFA;
inline constexpr std::size_t kApplyPerksFromBaseSlot = 0x101;

// Actor::VisitSpells(visitor): every spell an actor knows -- added to them,
// on their record, their race's, their record's leveled lists as resolved in
// their process -- each handed to the visitor's slot 1, which answers 1 to go
// on. HasSpell is this walk with a finder, and the combat AI's inventory is
// gathered through it. Not virtual, so detoured (Detours). CommonLib maps it
// as Actor::VisitSpells with the same pair.
inline constexpr REL::RelocationID kVisitSpells{37827, 38781};

// Character's CheckCast slot: can the actor cast this now, asked of each of
// its four magic casters. What the UseMagic package procedure (38727 on AE)
// asks of every spell on the record before choosing one.
inline constexpr std::size_t kCheckCastSlot = 0x110;

// --- learning by doing (dev/ENGINE_SKILLS.md) ---------------------------------

// Actor's UseSkill slot: (actor, skill, points, form, usage). Every NPC's is
// a bare `ret` (37647 on AE); the player's (40488) turns the points into
// skill XP. The engine calls it for the caster of a spell, whoever that is.
inline constexpr std::size_t kUseSkillSlot = 0xF7;

// A skill's usage values from its record: (skill, &useMult, &useOffset,
// &improveMult, &improveOffset) -> bool. What the player's skill advance
// (41561) reads. The SE body is an exact match.
inline constexpr REL::RelocationID kSkillUsage{26576, 27244};

// A bash's skill points: (total damage, has a shield) -> points, from
// f{Shield,Weapon}BashSkillUse{Mult,Base}. Pure; the hit handler's.
inline constexpr REL::RelocationID kBashSkillUse{25857, 26423};

// The shield an actor has equipped: (actor) -> TESObjectARMO*, or none.
// Exact SE match.
inline constexpr REL::RelocationID kEquippedShield{37624, 38577};

// Character's ActorValueOwner part: its table is the sixth of Character's
// (index 5 of VTABLE_Character; SE 261402, AE 207896), and its slot 3 is
// GetBaseActorValue (37519 on SE, 38464 on AE). The permanent value (37535 on
// SE, 38484 on AE) and the current one (38462 on AE) call the base through
// that slot, so the value view is one slot (progression/game/ValueView.h).
// The part sits 0xB0 into the actor before 1.6.629 and 0xB8 from it, as
// CommonLib's Actor::AsActorValueOwner has it and the executables' RTTI
// says (1.5.97, 1.6.1170, 1.7.104).
inline constexpr std::size_t kCharacterValueOwnerTable = 5;
inline constexpr std::size_t kGetBaseActorValueSlot = 3;
[[nodiscard]] inline std::ptrdiff_t ActorValueOwnerOffset()
{
    return REL::Module::get().version() < SKSE::RUNTIME_SSE_1_6_629 ? 0xB0 : 0xB8;
}

// (actor, value): the value's current and maximum marked stale in the
// cache on the actor's process, for the values whose info says the process
// caches them (kAIProcessCachesCurrentValue, kAIProcessCachesMaxValue) --
// the skills among them. The engine's own base setter calls it after every
// write (38465 on AE, through 37561 on SE); a value read with the cache
// fresh is the cache's, whatever the base now reads. Same ID on 1.7.104
// (an exact match); SE's by its place in the setter and its shape.
inline constexpr REL::RelocationID kMarkValueStale{37534, 38483};

// The melee and projectile hit handler, and inside it the call that hands
// the finished HitData to the victim's processing (38586 on AE, 37633 on
// SE): the call hit mods commonly hook. The weapon, Block and armour skill
// uses it makes just before are the player's alone.
inline constexpr REL::RelocationID kHitHandler{37673, 38627};
inline constexpr REL::VariantOffset kHitHandlerVictimCall{0x3C0, 0x4A8, 0};

// MagicCaster's request to cast (caster, magic item, target reference,
// a flag every caller read passes clear): prices the item for the caster's
// actor, refuses a caster with a spell in flight, else sets the spell and
// the desired target, state Start, and calls RequestCastImpl. What begins
// every hand cast: the player's attack handler's (42417 on AE), the
// UseMagic procedure's (29346) and the combat AI's own (49083), which is
// how a follower's staff is begun (PlayerCast.cpp, dev/MAGIC.md "A staff").
inline constexpr REL::RelocationID kRequestCast{33623, 34401};

// The combat AI's item count and its rebuild (dev/COMBAT_AI.md 0): a staff
// copy below its enchantment's cost counts as no copy, the cost asked of
// MagicItem::CalculateMagickaCost with a null caster at one call in each --
// SetItemCount's own, and the copy inlined in the rebuild. Both calls are
// rewritten to ask it of the actor (fix/StaffCharge.cpp), whose inventory is in
// rbp at the first and on the rebuild's frame at the second.
inline constexpr REL::RelocationID kCalculateMagickaCost{11213, 11321};
inline constexpr REL::RelocationID kSetItemCount{43653, 44884};
inline constexpr REL::VariantOffset kSetItemCountCostCall{0x4B, 0x43, 0};
inline constexpr REL::RelocationID kRebuildInventory{43648, 44879};
inline constexpr REL::VariantOffset kRebuildInventoryCostCall{0x56F, 0x2CA, 0};
inline constexpr REL::VariantOffset kRebuildInventoryFrame{0x140, 0xD0, 0};

} // namespace ft::game::addr

// Progression's code, in fp::game, names these as addr:: too.
namespace fp::game
{
namespace addr = ft::game::addr;
}
