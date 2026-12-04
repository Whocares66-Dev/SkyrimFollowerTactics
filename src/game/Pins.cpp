// Pins: what stays in a hand, and how the promise is kept. The rules are
// core/Loadout.cpp; this is where they meet the engine. Everything here runs
// on the game thread -- the tick, or a task the panel queued.

#include "game/Pins.h"

#include "core/I18n.h"
#include "core/Marks.h"
#include "core/Watchdog.h"
#include "fix/DispelHold.h"
#include "game/Addresses.h"
#include "game/AiScore.h"

#include "game/Log.h"
#include "game/Sensors.h"
#include "game/Sheet.h"

#include "game/Packages.h"
#include "game/PlayerCast.h"
#include "game/Roster.h"

#include "game/Bag.h"
#include "game/Tactics.h"
#include "game/Util.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Detours needs the Windows API declared first, and asks for it by name.
#include <Windows.h>

#include <detours/detours.h>

namespace ft::game
{
namespace
{

// What the panel has pinned on each follower. Written by the request task,
// read by the tick; both on the game thread, but the lock costs nothing and
// keeps the next writer honest.
std::recursive_mutex g_pinMutex;
// What the panel has pinned on each follower: the form, and the hands it is
// pinned to (None for armour and ammunition). Written by the request task,
// read by the tick; both on the game thread, but the lock costs nothing and
// keeps the next writer honest.
std::unordered_map<ft::ActorId, std::vector<Pin>> g_pins;
// What the panel has banned on each follower. Same lock, same thread.
std::unordered_map<ft::ActorId, Bans> g_bans;

// Above zero while an equip is OURS. The engine's equips and ours reach the
// same hook (RefuseEquipsAgainstPins), and only the engine's are ever
// refused. Per thread: an equip is synchronous, and the counter must not
// leak between the game thread and a task.
thread_local int g_ownEquipDepth = 0;

struct OwnEquip
{
    OwnEquip() noexcept
    {
        ++g_ownEquipDepth;
    }
    ~OwnEquip()
    {
        --g_ownEquipDepth;
    }
    OwnEquip(const OwnEquip &) = delete;
    OwnEquip &operator=(const OwnEquip &) = delete;
};

// Refusals already logged, one per follower, thing and copy (its variant, as
// the log spells it): the engine asks again every frame or so and one line
// says it, but another copy of the same thing is another decision and gets
// its own. Cleared when their pins change, so a fresh conflict is logged
// afresh.
std::unordered_set<std::string> g_refusedLogged;

// Violations already reported: the watchdog finds a pin off, or a banned
// thing on, every half second until the equip takes, and one event says so.
// A pin's by follower, form and hands, since two copies of a form may be
// pinned one per hand; a ban's with no hands. An entry goes when the pin is
// next seen on or the thing off, and a follower's all go when their book
// changes. A handful at most, so a list.
struct ViolationKey
{
    ft::ActorId actor{0};
    std::uint32_t form{0};
    Hand hands{Hand::None};

    [[nodiscard]] bool operator==(const ViolationKey &) const noexcept = default;
};
std::vector<ViolationKey> g_pinsEnforced;
std::vector<ViolationKey> g_bansEnforced;

// True the first time a violation is seen: it is news.
bool FirstReport(std::vector<ViolationKey> &reported, const ViolationKey &key)
{
    for (const ViolationKey &seen : reported)
        if (seen == key)
            return false;
    reported.push_back(key);
    return true;
}

void ClearReport(std::vector<ViolationKey> &reported, const ViolationKey &key)
{
    std::erase(reported, key);
}

void ClearReports(std::vector<ViolationKey> &reported, ft::ActorId actor)
{
    std::erase_if(reported, [actor](const ViolationKey &key) { return key.actor == actor; });
}

// The hand's equip slot record (Sensors.h).
const RE::BGSEquipSlot *HandSlot(Hand hand)
{
    return RE::TESForm::LookupByID<RE::BGSEquipSlot>(hand == Hand::Left ? kLeftHandSlot : kRightHandSlot);
}

// The hand a slot record names. EitherHand and no record are None.
Hand SlotHand(const RE::BGSEquipSlot *slot)
{
    switch (slot ? slot->GetFormID() : 0)
    {
    case kRightHandSlot:
        return Hand::Right;
    case kLeftHandSlot:
        return Hand::Left;
    case kBothHandsSlot:
        return Hand::Both;
    default:
        return Hand::None;
    }
}

// For the log: which hand an entry of the AI's list would go into.
const char *HandTag(Hand hand)
{
    switch (hand)
    {
    case Hand::Left:
        return "[L]";
    case Hand::Right:
        return "[R]";
    case Hand::Both:
        return "[LR]";
    default:
        return "";
    }
}

} // namespace

// The rules themselves are in core/Loadout.cpp, where they are tested.
// An equip or an unequip hands the engine the copy's own extra list, as
// SKSE's EquipItemEx and UnequipItemEx do (WornList, UnwornList): an
// equip handed no list is the engine's to resolve, and a second copy going
// into the other hand wants the spare one.
Holdable DescribeHoldable(RE::Actor *actor, RE::TESForm *form, const std::optional<ft::ItemVariant> &variant)
{
    Holdable thing;
    thing.form = form->GetFormID();
    thing.variant = variant;
    if (auto *weapon = form->As<RE::TESObjectWEAP>())
    {
        thing.kind = Kind::Weapon;
        thing.grip = TwoHanded(weapon) ? Grip::Both : Grip::Either;
        // The variant's count, for the one-copy rule: the one tempered
        // dagger has no second copy for the other hand though three plain
        // ones are in the bag; the form's, whichever variant.
        thing.count = CountVariant(actor, weapon, variant);
    }
    else if (auto *spell = form->As<RE::SpellItem>())
    {
        const auto type = spell->GetSpellType();
        if (IsPower(spell))
        {
            thing.kind = Kind::Voice; // readied in the voice slot, no hand
            return thing;
        }
        if (type != RE::MagicSystem::SpellType::kSpell)
            return thing; // an ability, a disease: nothing to hold
        thing.kind = Kind::Spell;
        // Never short of copies: a spell can be in both hands at once, and
        // the one-copy rule (KeptFromAI) must not keep it out of the other
        // hand as it keeps a lone dagger. Left at 1 until 2026-09-11, it
        // did exactly that, the opposite of what the tests prove.
        thing.count = 2;
        thing.grip = SpellGrip(spell);
        // Above the follower's skill: the combat AI never has it.
        thing.unusable = AboveSkillForAI(actor, spell);
    }
    else if (auto *armor = form->As<RE::TESObjectARMO>())
    {
        thing.slots = static_cast<std::uint32_t>(armor->GetSlotMask().underlying());
        thing.grip = ArmorGrip(armor);
        // A shield, or a mod's hand-held piece, is a weapon to the rules as
        // it is to the panel: chosen with the sword, and it takes a hand.
        thing.kind = thing.grip == Grip::None ? Kind::Armor : Kind::Weapon;
    }
    else if (form->Is(RE::FormType::Light))
    {
        thing.kind = Kind::Weapon;
        thing.grip = Grip::LeftOnly;
    }
    else if (auto *ammo = form->As<RE::TESAmmo>())
    {
        thing.kind = Kind::Ammo;
        thing.damage = ammo->GetRuntimeData().data.damage;
    }
    else if (form->Is(RE::FormType::Shout))
    {
        thing.kind = Kind::Voice;
    }
    return thing;
}

// Is this form readied in the voice slot: a power or a shout the actor has
// selected? Voice things have no hand; this is their "equipped".
namespace
{

bool EquipSpellIn(RE::Actor *actor, RE::SpellItem *spell, Hand hand);

bool InVoice(RE::Actor *actor, RE::TESForm *form)
{
    return actor && actor->GetActorRuntimeData().selectedPower == form;
}

} // namespace

std::vector<Pin> PinsOf(ft::ActorId id)
{
    std::scoped_lock lock(g_pinMutex);
    const auto it = g_pins.find(id);
    return it == g_pins.end() ? std::vector<Pin>{} : it->second;
}

Bans BansOf(ft::ActorId id)
{
    std::scoped_lock lock(g_pinMutex);
    const auto it = g_bans.find(id);
    return it == g_bans.end() ? Bans{} : it->second;
}

namespace
{

// Is the form in those hands right now?
bool EquippedIn(RE::Actor *actor, RE::TESForm *form, Hand hands)
{
    if (DescribeHoldable(actor, form).IsVoice())
        return InVoice(actor, form);
    if (auto *spell = form->As<RE::SpellItem>())
    {
        const auto &data = actor->GetActorRuntimeData();
        const bool left = data.selectedSpells[RE::Actor::SlotTypes::kLeftHand] == spell;
        const bool right = data.selectedSpells[RE::Actor::SlotTypes::kRightHand] == spell;
        return (!Overlap(hands, Hand::Left) || left) && (!Overlap(hands, Hand::Right) || right);
    }
    // A two-hander sits in the right hand; the left reports it too, or
    // nothing. Asking the right is enough.
    if (hands == Hand::Both)
        return actor->GetEquippedObject(false) == form;
    return actor->GetEquippedObject(hands == Hand::Left) == form;
}

// Put a pinned form on, in its hands. `now` clears the engine's queue flag:
// queued -- the potion path's shape, right in a fight -- the change waits
// for the actor's next update, and an actor gets no update while the clock
// is frozen, so a click in the panel showed nothing until the panel closed
// (20:26, Marcurio's boots). The click path takes `now`; the tick, with
// time running, keeps the queue.
//
// WITHOUT the engine's prevent-removal flag, since 2026-09-04. The flag is
// worn-item state that lives in the save, so it outlived the mod: with the
// DLL removed, the engine's equip-best swap had its unequip of a pinned
// dagger refused by the flag while its equip of the new sword went ahead,
// and the follower stood with both marked equipped in one hand. The pin is
// kept by the equip detour, the score hook and the watchdog, all of which
// exist only while the DLL does -- so now the pin does too, and nothing of
// ours is left in a save.
// For the log: the selected spell and the hand's caster, both hands. The
// two differ while a spell equip is only half done -- the menu's equip
// sounds once at the click and once more when the panel closes (14:19),
// and this says which half plays the second.
std::string CasterState(RE::Actor *actor)
{
    const auto &data = actor->GetActorRuntimeData();
    const auto name = [](const RE::MagicItem *spell) { return NameOr(spell, "-"); };
    const auto *left = actor->GetMagicCaster(RE::MagicSystem::CastingSource::kLeftHand);
    const auto *right = actor->GetMagicCaster(RE::MagicSystem::CastingSource::kRightHand);
    const auto *voice = data.selectedPower;
    return std::string("selected L=") + name(data.selectedSpells[RE::Actor::SlotTypes::kLeftHand]) +
           " R=" + name(data.selectedSpells[RE::Actor::SlotTypes::kRightHand]) + " voice=" + (NameOr(voice, "-")) +
           " -- caster L=" + name(left ? left->currentSpell : nullptr) +
           " R=" + name(right ? right->currentSpell : nullptr);
}

void UnequipForm(RE::Actor *actor, RE::TESForm *form, Hand hands, bool now,
                 const std::optional<ft::ItemVariant> &variant = std::nullopt);

// Whose request: the player's, from the panel, or a rule's -- the watchdog's
// putting-back counts as the rule's. One fact with three consequences,
// each where it applies: the log names them; a rule's pin in a fight goes
// over the remembered book and the player's into it; and the panel is
// exact about the copy where a rule means the variant (EquipPinned).
enum class By : std::uint8_t
{
    Player,
    Rule
};

void EquipPinned(RE::Actor *actor, RE::TESForm *form, Hand hands, bool now,
                 const std::optional<ft::ItemVariant> &variant, const void *row = nullptr, By by = By::Rule)
{
    auto *manager = RE::ActorEquipManager::GetSingleton();
    if (!manager)
        return;
    // The voice slot: a shout by the manager's own call, a power by the
    // spell equip with the Voice slot record (025BEE). Both a no-op when
    // already readied, as the hand equip is.
    if (auto *shout = form->As<RE::TESShout>())
    {
        if (!InVoice(actor, shout))
            manager->EquipShout(actor, shout);
        return;
    }
    if (auto *spell = form->As<RE::SpellItem>(); spell && DescribeHoldable(actor, spell).IsVoice())
    {
        if (!InVoice(actor, spell))
            manager->EquipSpell(actor, spell, RE::TESForm::LookupByID<RE::BGSEquipSlot>(kVoiceSlot));
        return;
    }
    if (auto *spell = form->As<RE::SpellItem>())
    {
        for (const Hand hand : {Hand::Left, Hand::Right})
        {
            if (Overlap(hands, hand))
                EquipSpellIn(actor, spell, hand);
        }
        return;
    }
    auto *object = form->As<RE::TESBoundObject>();
    if (!object)
        return;
    // A one-handed weapon goes to the hand asked for; everything else finds
    // its own slot.
    const RE::BGSEquipSlot *slot = nullptr;
    if (object->Is(RE::FormType::Weapon) && hands != Hand::Both && hands != Hand::None)
        slot = HandSlot(hands);
    const OwnEquip ours;
    // With the engine's equip sound, at the actor, as when a follower is
    // handed armour. The watchdog's putting-back sounds too: it only acts
    // when the thing is actually off, so each sound marks a real event.
    //
    // Which copy goes is the caller's kind of question -- the row clicked,
    // the plain stack, or the variant -- and the core's to answer over a
    // view of the bag (core/BagView.h, PlanEquip, tested): the incumbent
    // left alone, the stack before a row of its own, a listless copy by
    // null, the only copy in the other hand brought across and taken off
    // there first. A row token is matched against the bag's lists by
    // address and never dereferenced unmatched: the copy may have left
    // since the scan. The engine's own reading of the hand stands in for
    // the incumbent when the form is asked for, whichever copy.
    const Bag bag = ViewBag(actor, object);
    const ft::EquipAsk ask = by == By::Rule ? ft::EquipAsk::Variant : row ? ft::EquipAsk::Row : ft::EquipAsk::Stack;
    const bool formWorn = ask == ft::EquipAsk::Variant && !variant && EquippedIn(actor, object, hands);
    const ft::EquipPlan plan = ft::PlanEquip(bag.view, ask, variant, hands, row, formWorn);
    if (!plan.proceed)
        return;
    if (plan.unequipOther)
        UnequipForm(actor, form, Without(Hand::Both, hands), now, variant);
    RE::ExtraDataList *list = bag.ListAt(plan.row);
    log::pins.debug("{} equip {}{}: list [{}]{}", Describe(actor), log::NameOf(form), HandTag(hands), ListEntries(list),
                    row ? (static_cast<const void *>(list) == row ? " (the row clicked)" : " (the row clicked is gone)")
                        : "");
    manager->EquipObject(actor, object, list, 1, slot, !now, false, true, false);
    if (now && log::Enabled(log::Level::Debug))
    {
        const Carried carried = CarriedOf(actor, object);
        std::string lists;
        if (carried.entry && carried.entry->extraLists)
            for (const auto *each : *carried.entry->extraLists)
                lists += (lists.empty() ? "[" : " [") + ListEntries(each) + "]";
        log::pins.debug("{} after the equip, {} x{}: {}", Describe(actor), log::NameOf(form), carried.count,
                        lists.empty() ? "no lists" : lists);
    }
}

// Take a form off.
//
// Items go through the equip manager WITHOUT the prevent-equip flag: the
// Creation Kit wiki notes that flag does nothing for weapons on an NPC and
// works only too well for ammunition, leaving an archer holding a bow they
// cannot use. A spell or a shout goes off through the equip manager's own
// unequip, called by ID (UnequipSpellNow and UnequipShoutNow below), which
// takes effect on the frame it is asked for. It went through Papyrus's
// Actor.UnequipSpell until 2026-09-17, and the VM ran that a frame later --
// late enough that the panel, redrawing straight after the click, still saw
// the spell in hand and an unequip took two clicks.
//
// Not `Actor::DeselectSpell` (RELOCATION_ID(37820, 38769)), though CommonLib
// does declare that one. Read off 1.6.1170, it walks the four selected spell
// slots, nulls any holding the spell and tells that slot's caster, then
// clears selectedPower where what sits there is a SpellItem (form type
// 0x16). So it takes no hand -- it would clear the spell from BOTH, where
// this takes it out of the one asked, which per-hand pins care about -- and
// its form-type gate leaves a shout in the voice alone.
// Is the thing on anywhere it could be, and off from everywhere it is. An
// either-hand thing is asked about, and taken from, each hand in turn: the
// item code reads "both hands" as a two-hander's, which lives in the right,
// and a ban on a dagger in the left hand found nothing to take off (16:27,
// Marcurio's iron dagger).
bool OnAnywhere(RE::Actor *actor, RE::TESForm *form, const Holdable &described);
void TakeOffEverywhere(RE::Actor *actor, RE::TESForm *form, const Holdable &described, bool now);

// Is the item on, in a hand or worn? The no-op check before an unequip.
// A variant is asked of its rows' lists; the form, of any copy.
bool Worn(RE::Actor *actor, RE::TESBoundObject *object, Hand hands,
          const std::optional<ft::ItemVariant> &variant = std::nullopt)
{
    if (variant)
        return WornVariantList(actor, object, *variant, hands) != nullptr;
    if (hands != Hand::None)
        return EquippedIn(actor, object, hands);
    const Carried carried = CarriedOf(actor, object);
    return carried.entry && carried.entry->IsWorn();
}

} // namespace

// The engine's own unequips, which CommonLib declares for neither spell nor
// shout. The Papyrus natives behind Actor.UnequipSpell and
// Actor.UnequipShout are thin wrappers: they null-check, and tail-call
// these on the equip manager singleton (dev/COMMONLIB.md has the trace,
// Addresses.h the IDs). Calling them here does on THIS frame what the
// Papyrus dispatch does on the next.
void UnequipSpellNow(RE::Actor *actor, RE::SpellItem *spell, std::uint32_t source)
{
    auto *manager = actor && spell ? RE::ActorEquipManager::GetSingleton() : nullptr;
    if (!manager)
        return;
    // (manager, actor, spell, source), the source being Papyrus's aiSource
    // passed straight through: 0 the left hand, 1 the right, 2 the voice.
    // The function turns it into the matching equip slot itself.
    using func_t = void (*)(RE::ActorEquipManager *, RE::Actor *, RE::SpellItem *, std::uint32_t);
    static REL::Relocation<func_t> func{addr::kUnequipSpell};
    func(manager, actor, spell, source);
}

void UnequipShoutNow(RE::Actor *actor, RE::TESShout *shout)
{
    auto *manager = actor && shout ? RE::ActorEquipManager::GetSingleton() : nullptr;
    if (!manager)
        return;
    using func_t = void (*)(RE::ActorEquipManager *, RE::Actor *, RE::TESShout *);
    static REL::Relocation<func_t> func{addr::kUnequipShout};
    func(manager, actor, shout);
}

namespace
{

// Take a spell out of a hand, or an item off. A no-op when it is not
// there, like EquipSpellIn: a spell's unequip is a native call and a
// republish, and neither is owed for a hand that was already empty.
void UnequipForm(RE::Actor *actor, RE::TESForm *form, Hand hands, bool now,
                 const std::optional<ft::ItemVariant> &variant)
{
    // The voice: Papyrus's UnequipShout for a shout, UnequipSpell with the
    // voice source (2) for a power. Neither has a native in CommonLibSSE,
    // as a hand spell's unequip has not.
    if (DescribeHoldable(actor, form).IsVoice())
    {
        if (!InVoice(actor, form))
            return;
        // The voice is source 2 for a power; a shout has a call of its own.
        if (auto *shout = form->As<RE::TESShout>())
            UnequipShoutNow(actor, shout);
        else if (auto *power = form->As<RE::SpellItem>())
            UnequipSpellNow(actor, power, 2);
        return;
    }
    if (auto *spell = form->As<RE::SpellItem>())
    {
        for (const Hand hand : {Hand::Left, Hand::Right})
        {
            if (!Overlap(hands, hand) || !EquippedIn(actor, spell, hand))
                continue;
            UnequipSpellNow(actor, spell, hand == Hand::Left ? 0 : 1);
        }
        return;
    }
    if (auto *object = form->As<RE::TESBoundObject>())
    {
        if (!Worn(actor, object, hands, variant))
            return;
        // A one-handed weapon comes out of the hand named; anything else
        // out of wherever it is.
        const RE::BGSEquipSlot *slot = nullptr;
        if (object->Is(RE::FormType::Weapon) && (hands == Hand::Left || hands == Hand::Right))
            slot = HandSlot(hands);
        RE::ExtraDataList *list =
            variant ? WornVariantList(actor, object, *variant, hands) : WornList(actor, object, hands);
        if (auto *manager = RE::ActorEquipManager::GetSingleton())
            manager->UnequipObject(actor, object, list, 1, slot, !now, false, true, false, nullptr);
    }
}

bool OnAnywhere(RE::Actor *actor, RE::TESForm *form, const Holdable &described)
{
    if (described.IsVoice())
        return InVoice(actor, form);
    if (described.variant)
    {
        auto *object = form->As<RE::TESBoundObject>();
        return object && Worn(actor, object, Hand::None, described.variant);
    }
    if (described.grip == Grip::Either)
        return EquippedIn(actor, form, Hand::Left) || EquippedIn(actor, form, Hand::Right);
    if (described.grip == Grip::None)
    {
        auto *object = form->As<RE::TESBoundObject>();
        return object && Worn(actor, object, Hand::None);
    }
    return EquippedIn(actor, form, Reach(described.grip));
}

void TakeOffEverywhere(RE::Actor *actor, RE::TESForm *form, const Holdable &described, bool now)
{
    if (described.grip == Grip::Either)
    {
        UnequipForm(actor, form, Hand::Left, now, described.variant);
        UnequipForm(actor, form, Hand::Right, now, described.variant);
        return;
    }
    UnequipForm(actor, form, described.grip == Grip::None ? Hand::None : Reach(described.grip), now, described.variant);
}

// An item as a pin or ban event names it: form and name, the hand, which
// copy, and who changed the book -- player, rule, fight-end, save, game --
// where someone did (nullptr for the watchdog putting a promise back).
std::vector<log::Field> ItemFields(std::uint32_t form, const std::optional<ft::ItemVariant> &variant, Hand hands,
                                   const char *by)
{
    std::vector<log::Field> fields;
    log::AppendForm(fields, "itemFormId", "itemName", form);
    fields.emplace_back("hand", HandTag(hands));
    fields.emplace_back("variant", ft::VariantText(variant));
    if (by)
        fields.emplace_back("by", by);
    return fields;
}

// Before something new goes on, whatever it displaces is unpinned, so the
// book and the body agree: the engine's own displacement would leave the
// old pin in the book, and the watchdog would put it straight back over the
// new thing. Taking it off is the engine's, in the equip that follows.
// A request applied to the book (core's ApplyRequest), and what gave way
// logged. Only the book changes here. What gave way is NOT taken off: the
// engine's equip displaces it -- a weapon or spell from the hand it takes,
// armour from shared body slots, arrows from the quiver, a power or shout
// from the voice -- so the explicit unequip that used to follow did
// nothing for items and spells and undid the new equip for the voice (its
// spell unequip is a deferred Papyrus call, which landed a frame after the
// new power was in and emptied the slot, 2026-09-05). The unequip was
// needed while pinned items carried the engine's prevent-removal flag,
// which refused the engine's own swap; the flag went on 2026-09-04, and
// this went with it. The one unequip that stays is the move of a
// follower's only weapon to the other hand, in Wear. Which books the
// request goes into is the layer's (core/Watchdog.h, Layers). A pin
// displaced that is still held in the book the layer lies over is
// overridden while the rule's pin lasts rather than released.
void ApplyToBook(RE::Actor *actor, ft::Layers &layers, std::vector<Pin> &pins, Layer layer, PinRequest request,
                 const Holdable &incoming, Hand hands, bool moving, bool dualWield, const char *by)
{
    const char *const why = request == PinRequest::Ban ? "banned" : "to make room";
    const std::vector<Displaced> displaced = layers.Apply(pins, layer, request, incoming, hands, moving, dualWield);
    const std::vector<Pin> *beneath = layers.Beneath(layer);
    for (const Displaced &gone : displaced)
    {
        const std::string name = log::NameOf(RE::TESForm::LookupByID(gone.form));
        std::vector<log::Field> fields = ItemFields(gone.form, gone.variant, gone.hands, by);
        if (beneath && FindPin(*beneath, gone.form, gone.variant))
        {
            log::AppendForm(fields, "overriddenByFormId", "overriddenByName", incoming.form);
            log::pins.event(log::Level::Info, "pin.overridden", actor, fields,
                            "{} unpinning {}{} while a rule pins {} over it", Describe(actor), name,
                            HandTag(gone.hands), log::NameOf(RE::TESForm::LookupByID(incoming.form)));
            continue;
        }
        fields.emplace_back("reason", why);
        log::pins.event(log::Level::Info, "pin.released", actor, fields, "{} unpinning {}{} -- {}", Describe(actor),
                        name, HandTag(gone.hands), why);
    }
}

// The watchdog: put back any pinned form the game has taken off, and forget
// pins for items no longer carried.
//
// Its own pass, not a rider on the inventory scan, and gated on the pin map:
// with nothing pinned it costs a lock and a look at an empty map. With pins
// it asks the engine for each pinned item's entry alone -- a walk of pointer
// compares, no names, no strings -- so a follower with two pins costs two
// lookups a tick, not a sweep of the bag.
//
// When a pin goes back is the core's PutBackNow, tested: at once, except a
// hand pin while one of OUR casts is in progress -- the UseMagic package
// has the hand, and the dagger goes back once the spell has left it. The
// first version stood every hand pin down for the whole fight, against the
// flicker of the combat AI wanting a pinned hand for its own spell; the
// score hook now keeps the AI's choice off a pinned hand, and the
// stand-down left Marcurio dagger-less from his first Lightning Bolt to the
// end of the fight (12:37).
// For the log: what each hand holds right now, spell or item.
std::string HandsState(RE::Actor *actor)
{
    const auto name = [](const RE::TESForm *form) { return NameOr(form, "-"); };
    return CasterState(actor) + " -- held L=" + name(actor->GetEquippedObject(true)) +
           " R=" + name(actor->GetEquippedObject(false));
}

// The copy an equip is judged as, for the log: its variant as the events
// spell it, or that the engine was left to pick one.
std::string CopyText(const std::optional<ft::ItemVariant> &variant)
{
    return variant ? ft::VariantText(variant) : std::string("no list named");
}

// What is where a put-back pin goes, for the log: the voice's power or shout,
// or what the pinned hand holds (the right, for both hands). Nothing for
// armour, whose slots this does not read.
std::uint32_t DisplacedBy(RE::Actor *actor, const Pin &pin)
{
    const RE::TESForm *there = nullptr;
    if (pin.thing.IsVoice())
        there = actor->GetActorRuntimeData().selectedPower;
    else if (pin.hands == Hand::Left)
        there = actor->GetEquippedObject(true);
    else if (pin.hands != Hand::None)
        there = actor->GetEquippedObject(false);
    return there ? there->GetFormID() : 0;
}

// A pin found off and put back. The first time for this violation it is
// pin.enforced; the repeats, while the equip does not take, go to debug,
// where a line that keeps coming says the equip detour has missed a path,
// and the hand state beside it says which.
void ReportEnforced(RE::Actor *actor, const Pin &pin, RE::TESForm *form, bool first, const char *reason)
{
    if (!first)
    {
        log::pins.debug("{} pinned {}{} still off ({}) -- putting it back again -- {}", Describe(actor),
                        log::NameOf(form), HandTag(pin.hands), reason, HandsState(actor));
        return;
    }
    std::vector<log::Field> fields = ItemFields(pin.thing.form, pin.thing.variant, pin.hands, nullptr);
    log::AppendForm(fields, "displacedByFormId", "displacedByName", DisplacedBy(actor, pin));
    fields.emplace_back("reason", reason);
    log::pins.event(log::Level::Info, "pin.enforced", actor, fields, "{} pinned {}{} {} -- putting it back -- {}",
                    Describe(actor), log::NameOf(form), HandTag(pin.hands), reason, HandsState(actor));
}

// --- pins over a fight -------------------------------------------------------
//
// What the book held when a fight began is put back when it ends. The rules
// pin for the fight -- the bow at range, Flames over the travelling dagger,
// None to let the AI choose -- and every one of those displaces or drops a
// pin the player made in the panel. The player's pins are what the follower
// travels in, and a fight should not rewrite them: the outfit goes back on,
// the dagger goes back in hand, the rule's bow is let go. A pin the player
// makes in the panel DURING the fight is applied to the remembered book
// too, so it is what comes back. Keyed by follower; the transitions are
// read on the watchdog's tick, which already asks IsInCombat every half
// second.
// Each actor's books beneath the one in force (core/Watchdog.h, Layers):
// the player's own, and across a fight what was pinned before it and its
// opening. Every change to the book in force goes through these, which is
// where the layers' order is kept.
std::unordered_map<ft::ActorId, ft::Layers> g_layers;

// A layer's pins have gone: what it pinned is let go, what it displaced is
// pinned again. Which is which is the core's Settle, tested: a pin is let
// go IN PLACE -- the bow stays in hand, the cuirass stays on, the AI's to
// change as it likes -- unless something from beneath is coming back to
// that hand or slot, in which case it is taken off to make way. Taking
// everything off left Jenassa stripped after a fight that began with an
// empty book (21:02). At the end of a fight the watchdog, running next in
// the same pass and now out of combat, puts the restored pins back on;
// after a rule's lapse the caller does. Under g_pinMutex.
enum class Lapsed : std::uint8_t
{
    Fight, // the fight is over
    Rule   // the rule that pinned it no longer holds
};

void ReportSettled(RE::Actor *actor, const Settled &settle, Lapsed why)
{
    const bool fight = why == Lapsed::Fight;
    const char *const by = fight ? "fight-end" : "rule-lapse";
    const char *const lead = fight ? "fight over" : "its rule no longer holds";
    for (const Released &gone : settle.released)
    {
        auto *thing = RE::TESForm::LookupByID(gone.form);
        if (!thing)
            continue;
        const std::string name = NameOr(thing, "?");
        std::vector<log::Field> fields = ItemFields(gone.form, gone.variant, gone.hands, by);
        if (gone.takeOff)
        {
            fields.emplace_back("reason", fight ? "pinned in the fight; what was there before comes back"
                                                : "its rule no longer holds; what was pinned beneath comes back");
            log::pins.event(log::Level::Info, "pin.released", actor, fields,
                            "{} {} -- {}{} comes off; what was pinned beneath it comes back", Describe(actor), lead,
                            name, HandTag(gone.hands));
            UnequipForm(actor, thing, gone.hands, true, gone.variant);
            continue;
        }
        // Forgetting the pin is the whole of it: nothing on the item marks
        // it pinned, so there is nothing to lift.
        fields.emplace_back("reason", fight ? "pinned in the fight; the item stays on"
                                            : "its rule no longer holds; the item stays on");
        log::pins.event(log::Level::Info, "pin.released", actor, fields, "{} {} -- {}{} stays on, unpinned",
                        Describe(actor), lead, name, HandTag(gone.hands));
    }
    for (const Pin &pin : settle.restored)
    {
        const auto *thing = RE::TESForm::LookupByID(pin.thing.form);
        log::pins.event(log::Level::Info, "pin.restored", actor,
                        ItemFields(pin.thing.form, pin.thing.variant, pin.hands, by), "{} {} -- {}{} pinned again",
                        Describe(actor), lead, log::NameOf(thing), HandTag(pin.hands));
    }
    if (!settle.Changed())
        return;
    // A fresh start for the refusal log: the book is what it was.
    g_refusedLogged.clear();
    actor->Update3DModel();
}

// Note a follower entering or leaving combat, and return what the end of a
// fight let go and pinned again. Under g_pinMutex.
Settled NoteFight(RE::Actor *actor, std::vector<Pin> &pins, bool fighting)
{
    ft::Layers &layers = g_layers[actor->GetFormID()];
    const bool began = fighting && !layers.fight.fighting;
    const auto settled = layers.Note(pins, fighting);
    if (began && !pins.empty())
        log::pins.debug("{} fight begins -- {} pin(s) remembered for after it", Describe(actor), pins.size());
    if (!settled)
        return {};
    ReportSettled(actor, *settled, Lapsed::Fight);
    return *settled;
}

// Do they still HAVE it -- which is not the same as wearing it. A pin is
// dropped for this and nothing else: taking a thing off is the player's or
// the AI's business, and a pin exists precisely to answer that. Each kind
// is asked the engine's own way: an item while a copy is in the bag; a
// spell or a power while HasSpell says they know it -- its walk, which
// Progression's spell view stands in front of, so a spell forgotten there,
// or taken by a script or the console, is gone here too; a shout while
// HasShout finds it on their record's list (38783 on AE reads only that).
//
// Asked in two places and defined once, because the two disagreeing is the
// bug this fixed: the watchdog dropped a pin only when the thing was gone,
// while a load demanded it be WORN and forgot every pin on a thing the
// follower had merely sheathed or swapped. Dismiss a follower, let them
// change what they hold, save, load, take them back, and the pins were
// gone while the bans -- which never asked -- were still there
// (dev/PIN_RELOAD.md, reported in play 2026-09-19).
bool StillCarried(RE::Actor *actor, RE::TESForm *thing, const std::optional<ft::ItemVariant> &variant)
{
    if (!actor || !thing)
        return false;
    if (auto *spell = thing->As<RE::SpellItem>())
        return actor->HasSpell(spell);
    if (auto *shout = thing->As<RE::TESShout>())
        return actor->HasShout(shout);
    auto *object = thing->As<RE::TESBoundObject>();
    if (!object)
        return true; // nothing that can be worn or readied: left alone
    return CountVariant(actor, object, variant) > 0;
}

void EnforcePins(const std::vector<RE::Actor *> &followers)
{
    // The book is read and changed under the lock; the engine is acted on
    // after it, as ReleaseKind does: an equip re-enters the equip detour,
    // and the combat AI's scoring takes the same lock.
    struct Deferred
    {
        RE::Actor *actor;
        RE::TESForm *form;
        Hand hands;
        bool takeOff;
        Holdable described;
        std::optional<ft::ItemVariant> variant;
    };
    std::vector<Deferred> todo;
    std::unique_lock lock(g_pinMutex);

    for (auto *actor : followers)
    {
        // Every follower, pins or none: a fight that begins with an empty
        // book and ends with a rule's pin in it still has to be put right.
        const ft::ActorId id = actor->GetFormID();
        auto &pins = g_pins[id];
        const bool fighting = actor->IsInCombat();
        const Settled settled = NoteFight(actor, pins, fighting);
        // What the end of a fight pinned again goes back on in this same
        // pass, and was reported as pin.restored: counted as reported, so
        // putting it back is not reported again as a violation.
        for (const Pin &restored : settled.restored)
            FirstReport(g_pinsEnforced, {id, restored.thing.form, restored.hands});
        // The forms the end of a fight let go: a banned thing a rule had
        // pinned for the fight is taken off below, and that is the fight
        // ending, not a promise broken.
        std::vector<std::uint32_t> lapsed;
        lapsed.reserve(settled.released.size());
        for (const Released &gone : settled.released)
            lapsed.push_back(gone.form);

        // A pin whose form no plugin defines any more is nobody's, in the
        // book in force and in those beneath it.
        const auto undefined = [](const Pin &pin) { return RE::TESForm::LookupByID(pin.thing.form) == nullptr; };
        std::erase_if(pins, undefined);
        g_layers[id].ForgetIf(undefined);

        // What each pin's thing is, and how it reads: spells first, since a
        // SpellItem is a bound object too and the inventory branch dropped
        // every spell pin as "no longer carried" (00:26, Close Wounds).
        // Out of combat the engine's equip-best put a sword over pinned
        // Flames every update, and the watchdog put it back every tick --
        // the draw loop of 17:31. The equip detour refuses that sword now,
        // for items as for spells; if that line repeats, the detour has
        // missed a path, and the hand state beside it says which.
        struct PinRead
        {
            RE::TESForm *form{nullptr};
            const char *why{"taken off"};
            std::optional<ft::ItemVariant> variant;
        };
        const bool casting = IsMidCast(actor);
        std::vector<PinRead> pinReads;
        std::vector<ft::PinSeen> pinsSeen;
        pinReads.reserve(pins.size());
        pinsSeen.reserve(pins.size());
        for (const Pin &pin : pins)
        {
            PinRead read;
            read.form = RE::TESForm::LookupByID(pin.thing.form);
            ft::PinSeen seen;
            if (pin.thing.IsVoice())
            {
                // A shout is no bound object and a power is no hand spell:
                // readied or not is the voice slot, and back it goes.
                seen.carried = StillCarried(actor, read.form, {});
                seen.on = seen.carried && InVoice(actor, read.form);
                read.why = "put away from the voice";
            }
            else if (read.form->Is(RE::FormType::Spell))
            {
                // Known, or the pin goes: a spell forgotten has nothing to
                // put back.
                seen.carried = StillCarried(actor, read.form, {});
                seen.on = seen.carried && EquippedIn(actor, read.form, pin.hands);
                read.why = "put away";
            }
            else if (auto *object = read.form->As<RE::TESBoundObject>())
            {
                // A pin on a variant asks after its rows: none left, the
                // pin goes; on, by a row of the variant worn where the pin
                // says, not the form's.
                read.variant = pin.thing.variant;
                seen.carried = StillCarried(actor, read.form, read.variant);
                seen.on = seen.carried && Worn(actor, object, pin.hands, read.variant);
            }
            else
            {
                // Nothing that can be worn or readied: left alone.
                seen.on = true;
            }
            if (seen.on)
                ClearReport(g_pinsEnforced, {id, pin.thing.form, pin.hands});
            pinReads.push_back(std::move(read));
            pinsSeen.push_back(seen);
        }

        // And what each ban's thing is. A banned thing found on comes off
        // -- unless a pin holds it (a rule's instruction, the player's own,
        // wins for as long as it lasts) or one of our casts has the hand.
        // The score hook and the equip detour keep this from happening;
        // this is what answers it when it has.
        Bans none;
        const auto bansIt = g_bans.find(id);
        Bans &bans = bansIt != g_bans.end() ? bansIt->second : none;
        std::vector<RE::TESForm *> banForms;
        std::vector<Holdable> banDescribed;
        std::vector<ft::BanSeen> bansSeen;
        banForms.reserve(bans.size());
        banDescribed.reserve(bans.size());
        bansSeen.reserve(bans.size());
        for (const Banned &ban : bans)
        {
            auto *thing = RE::TESForm::LookupByID(ban.form);
            banForms.push_back(thing);
            banDescribed.push_back(thing ? DescribeHoldable(actor, thing, ban.variant) : Holdable{});
            ft::BanSeen seen;
            if (!thing)
            {
                banDescribed.back() = Holdable{};
                bansSeen.push_back(seen); // nothing on, nothing to do
                continue;
            }
            // A ban holds while there is something for it to hold about,
            // exactly as a pin does (StillCarried): a row of the variant it
            // names, any copy of the form where it names none.
            seen.carried = StillCarried(actor, thing, ban.variant);
            seen.pinned = FindPin(pins, banDescribed.back()) != nullptr;
            seen.on = OnAnywhere(actor, thing, banDescribed.back());
            if (!seen.on || seen.pinned)
                ClearReport(g_bansEnforced, {id, ban.form, Hand::None});
            bansSeen.push_back(seen);
        }

        // What the pass does, and in what order: the pins put back first,
        // then the banned things taken off (core/Watchdog.h, PlanWatch,
        // tested). The engine is acted on after the lock, below.
        const ft::WatchPlan plan = ft::PlanWatch(pins, pinsSeen, bans, bansSeen, fighting, casting, lapsed);
        for (const ft::WatchStep &step : plan.steps)
        {
            if (step.act == ft::WatchAct::PutBack)
            {
                const Pin &pin = pins[step.index];
                const PinRead &read = pinReads[step.index];
                ReportEnforced(actor, pin, read.form, FirstReport(g_pinsEnforced, {id, pin.thing.form, pin.hands}),
                               read.why);
                todo.push_back({actor, read.form, pin.hands, false, {}, read.variant});
                continue;
            }
            const Banned &ban = bans[step.index];
            RE::TESForm *thing = banForms[step.index];
            if (FirstReport(g_bansEnforced, {id, ban.form, Hand::None}))
            {
                Hand foundIn = Hand::None;
                for (const Hand hand : {Hand::Left, Hand::Right})
                    if (EquippedIn(actor, thing, hand))
                        foundIn = foundIn | hand;
                log::pins.event(
                    log::Level::Info, "ban.enforced", actor,
                    ItemFields(thing->GetFormID(), ban.variant, foundIn, step.afterFight ? "fight-end" : nullptr),
                    "{} has banned {}{} on{} -- taking it off", Describe(actor), log::NameOf(thing), HandTag(foundIn),
                    step.afterFight ? ", a rule's pin on it gone with the fight" : "");
            }
            todo.push_back({actor, thing, Hand::None, true, banDescribed[step.index], ban.variant});
        }

        // The pins and bans with nothing left to hold, from the back so
        // the indices still name them.
        for (auto i = plan.dropPins.rbegin(); i != plan.dropPins.rend(); ++i)
        {
            const Pin &pin = pins[*i];
            const PinRead &read = pinReads[*i];
            std::vector<log::Field> fields = ItemFields(pin.thing.form, read.variant, pin.hands, "game");
            fields.emplace_back("reason", "no longer carried");
            log::pins.event(log::Level::Info, "pin.released", actor, fields, "{} no longer carries {} -- pin dropped",
                            Describe(actor), log::NameOf(read.form));
            ClearReport(g_pinsEnforced, {id, pin.thing.form, pin.hands});
            // Out of the books beneath as well: one left there would come
            // back with the next lapse and be dropped again each tick.
            g_layers[id].Forget(pin.thing);
            pins.erase(pins.begin() + static_cast<std::ptrdiff_t>(*i));
        }
        for (auto i = plan.dropBans.rbegin(); i != plan.dropBans.rend(); ++i)
        {
            const Banned &ban = bans[*i];
            std::vector<log::Field> fields = ItemFields(ban.form, ban.variant, Hand::None, "game");
            fields.emplace_back("reason", "no longer carried");
            log::pins.event(log::Level::Info, "ban.released", actor, fields, "{} no longer carries {} -- ban dropped",
                            Describe(actor), log::NameOf(banForms[*i]));
            ClearReport(g_bansEnforced, {id, ban.form, Hand::None});
            bans.erase(bans.begin() + static_cast<std::ptrdiff_t>(*i));
        }
    }

    std::erase_if(g_pins, [](const auto &entry) { return entry.second.empty(); });

    lock.unlock();
    for (const Deferred &d : todo)
    {
        if (d.takeOff)
            TakeOffEverywhere(d.actor, d.form, d.described, false);
        else
            EquipPinned(d.actor, d.form, d.hands, false, d.variant);
    }
}

// --- keeping the AI to the pins ------------------------------------------
//
// The combat AI chooses from a list of its own, the combat inventory it
// builds when a fight begins: spells and items together, scored, in seven
// arrays by role. It does not read their spell lists or their bag again during
// the fight -- Firebolt was cast after being removed from their record, a
// removed dagger never was. So a pin is kept by answering THAT list's
// scoring, below: an entry that would take a pinned hand scores zero when
// the AI asks. Nothing of theirs changes, nothing is saved, and the engine
// discards the list when the fight ends, so there is nothing to restore.
// Two earlier ways were dropped: removing competing spells from their record
// for the life of a pin (it worked, and left them without those for every
// menu, script and mod in between), and erasing entries from the list on
// each tick (a race the AI won; it re-lists every few seconds).

// What the combat AI is choosing from: its combat inventory, seven arrays
// of scored options built for the fight. Logged once per fight, by name,
// to learn the layout -- the AI cast a spell we had removed from their lists
// (03:18), so this list, not those, is what it reads.
std::unordered_set<ft::ActorId> g_probedFights;
// Entries whose zeroed score has been logged this fight: once each.
std::unordered_set<const RE::CombatInventoryItem *> g_zeroedOnce;

// HOW A PIN IS KEPT FROM THE AI. Its list of options is a list of scored
// entries, and it asks each entry for its score every time it decides
// what to hold. That call is a virtual, so its slot in each entry class's
// table is ours: ZERO for an entry the pins keep from the AI, the class's
// own answer for everything else. Reactive and exact -- nothing is
// computed until the AI asks, and however often it re-lists its options
// (every few seconds, for the range it is at) the answer is the same.
// The classes are hooked at load from the address library's table; any
// class first seen in a list at combat start is hooked then, in case the
// table missed one. The original is kept per vtable.
using ScoreFn = float (*)(RE::CombatInventoryItem *, RE::CombatController *);
std::unordered_map<std::uintptr_t, ScoreFn> g_scoreOriginals;
using addr::kCalculateScoreSlot;
// The equip check, replaced beside the score in the same tables, and what
// each table is, for the log.
using GateFn = bool (*)(RE::CombatInventoryItem *, RE::CombatController *);
std::unordered_map<std::uintptr_t, GateFn> g_gateOriginals;
std::unordered_map<std::uintptr_t, std::string> g_classNames;
using addr::kCheckShouldEquipSlot;

// The actor whose AI this controller is, or null. The hook fires for every
// creature's AI, not only a follower's, and the attacker is found by its
// HANDLE, which the handle table validates: the cached pointer beside it
// read as the value 1 for a cave bear's controller and crashed the game
// twice (15:04, 15:12). A controller whose inventory does not point back
// at it is not the shape we expect, and is left alone.
RE::NiPointer<RE::Actor> AttackerOf(RE::CombatController *controller)
{
    if (!controller || !controller->inventory || controller->inventory->parentController != controller)
        return {};
    return controller->attackerHandle.get();
}

// Kept from the AI: banned, or pinned against. A ban is looked up by form
// alone, whatever hand the entry is for. The hook runs for EVERY actor the
// combat AI scores for, so an actor with no pins and no bans -- every
// creature in the cell, and a follower nobody has touched -- is answered
// with no more than the lock and two map lookups; the record and the
// inventory are only read for the few with a book.
bool ShadowedEntry(RE::CombatInventoryItem *entry, RE::Actor *actor, const char *&why)
{
    // A flag read, ahead of the lock: out of the player's service the book
    // waits for them to rejoin (Pins.h).
    if (!entry || !entry->item || !actor || !actor->IsPlayerTeammate() || !IsOnRosterCached(actor->GetFormID()))
        return false;
    std::vector<Pin> pins;
    Bans bans;
    {
        std::scoped_lock lock(g_pinMutex);
        if (const auto it = g_pins.find(actor->GetFormID()); it != g_pins.end())
            pins = it->second;
        if (const auto it = g_bans.find(actor->GetFormID()); it != g_bans.end())
            bans = it->second;
    }
    if (pins.empty() && bans.empty())
        return false;
    // The rule is core's (ShadowOf, tested); this reads what it asks for.
    // The other hand is read here because the AI's entry for a staff --
    // a weapon it handles as magic, listed per hand as a spell is, with no
    // count behind it -- would otherwise put Jenassa's one Staff of Flames
    // in both hands (18:56).
    const Holdable thing = DescribeHoldable(actor, entry->item);
    const Hand slot = SlotHand(entry->itemSlot.equipSlot);
    auto *object = entry->item->As<RE::TESBoundObject>();
    const std::vector<ItemVariant> rows = object ? RowsOf(actor, object) : std::vector<ItemVariant>{};
    const bool heldInOtherHand =
        (slot == Hand::Left || slot == Hand::Right) && actor->GetEquippedObject(slot != Hand::Left) == entry->item;
    switch (ShadowOf(pins, bans, thing, slot, rows, heldInOtherHand))
    {
    case Shadow::Banned:
        why = "banned";
        return true;
    case Shadow::OnlyOneInOtherHand:
        why = "the only one, in the other hand";
        return true;
    case Shadow::PinnedAgainst:
        why = "pinned against";
        return true;
    default:
        return false;
    }
}

// The originals are looked up and the once-set touched under the pin
// mutex: the AI scores on its own schedule, and ProbeCombatInventory adds
// classes and clears the set from the tick.
float ScoreHook(RE::CombatInventoryItem *self, RE::CombatController *controller)
{
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(self);
    ScoreFn originalFn = nullptr;
    {
        std::scoped_lock lock(g_pinMutex);
        const auto original = g_scoreOriginals.find(vtable);
        if (original != g_scoreOriginals.end())
            originalFn = original->second;
    }
    // Cannot happen -- a class's original is recorded before its slot is
    // written -- and if it does the entry keeps its last score rather than
    // being silently scored 0 for everyone.
    if (!originalFn)
        return self->itemScore;
    const RE::NiPointer<RE::Actor> actor = AttackerOf(controller);
    // The engine's answer as src/fix/ corrects it, for every actor; then a
    // follower's own -- perks, immunities, variety, their spells standing
    // down for a rule's cast (AiScore.h) -- and the pins and bans over it:
    // a zero here stays zero.
    const float fixed = fix::HoldBackDispellers(self, actor.get(), originalFn(self, controller));
    const float score = FollowerScore(self, controller, actor.get(), fixed);
    const char *why = "";
    if (!ShadowedEntry(self, actor.get(), why))
    {
        NoteAnswer(self, controller, actor.get(), score);
        return score;
    }
    NoteAnswer(self, controller, actor.get(), 0.0f);
    bool first = false;
    {
        std::scoped_lock lock(g_pinMutex);
        first = g_zeroedOnce.insert(self).second;
    }
    if (first)
    {
        log::pins.debug("{} AI asked the score of {}{}: {:.2f}, answered 0 ({})", Describe(actor.get()),
                        log::NameOf(self->item), HandTag(SlotHand(self->itemSlot.equipSlot)), score, why);
    }
    return 0.0f;
}

// The engine's equip check, and then ours: a follower's self-targeting
// damage spell that check refuses may still be equipped (AiScore.h).
bool GateHook(RE::CombatInventoryItem *self, RE::CombatController *controller)
{
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(self);
    GateFn originalFn = nullptr;
    {
        std::scoped_lock lock(g_pinMutex);
        if (const auto original = g_gateOriginals.find(vtable); original != g_gateOriginals.end())
            originalFn = original->second;
    }
    if (!originalFn)
        return false;
    if (originalFn(self, controller))
        return true;
    const RE::NiPointer<RE::Actor> actor = AttackerOf(controller);
    return SelfDamageMayEquip(self, controller, actor.get());
}

void WatchScoresIn(std::uintptr_t vtable, const char *what)
{
    std::scoped_lock lock(g_pinMutex);
    if (g_scoreOriginals.contains(vtable))
        return;
    // The originals are recorded BEFORE the slots are written, so a call
    // that lands between the two finds them.
    REL::Relocation<std::uintptr_t> table{vtable};
    const auto slot = table.address() + kCalculateScoreSlot * sizeof(std::uintptr_t);
    g_scoreOriginals[vtable] = reinterpret_cast<ScoreFn>(*reinterpret_cast<std::uintptr_t *>(slot));
    const auto gate = table.address() + kCheckShouldEquipSlot * sizeof(std::uintptr_t);
    g_gateOriginals[vtable] = reinterpret_cast<GateFn>(*reinterpret_cast<std::uintptr_t *>(gate));
    g_classNames[vtable] = what;
    table.write_vfunc(kCalculateScoreSlot, ScoreHook);
    table.write_vfunc(kCheckShouldEquipSlot, GateHook);
    log::pins.debug("watching the AI's score and equip check of {} (vtable {:X})", what, vtable);
}

void WatchScoreOf(RE::CombatInventoryItem *entry)
{
    if (!entry)
        return;
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(entry);
    {
        std::scoped_lock lock(g_pinMutex);
        if (g_scoreOriginals.contains(vtable))
            return;
    }
    // A class the load-time table did not name: say so, with the entry's
    // last score as a check that the slot is the scoring one.
    log::pins.debug("an AI entry class not in the table: entries like {} (last score {:.2f})", log::NameOf(entry->item),
                    entry->itemScore);
    WatchScoresIn(vtable, "entries of an unlisted class");
}

void ProbeCombatInventory(RE::Actor *actor)
{
    const ft::ActorId id = actor->GetFormID();
    auto *controller = actor->GetActorRuntimeData().combatController;
    if (!controller || !controller->inventory)
    {
        g_probedFights.erase(id);
        return;
    }
    // The engine fills the list a moment after the fight begins: an empty
    // one is asked again next tick, or it reads as every spell left out.
    const bool filled =
        std::ranges::any_of(controller->inventory->inventoryItems, [](const auto &items) { return !items.empty(); });
    if (!filled || !g_probedFights.insert(id).second)
        return;
    {
        std::scoped_lock lock(g_pinMutex);
        g_zeroedOnce.clear();
    }
    // Every class of entry gets its score watched; the names are built
    // only when the log would take them.
    const bool logging = log::Enabled(log::Level::Debug);
    std::unordered_set<const RE::TESForm *> listed;
    for (int slot = 0; slot < 7; ++slot)
    {
        std::string names;
        for (const auto &entry : controller->inventory->inventoryItems[slot])
        {
            const auto *form = entry ? entry->item : nullptr;
            listed.insert(form);
            if (logging)
                names += (names.empty() ? "" : ", ") + std::string(NameOr(form, "?")) +
                         HandTag(entry ? SlotHand(entry->itemSlot.equipSlot) : Hand::None);
            WatchScoreOf(entry.get());
        }
        if (logging)
            log::pins.debug("{} combat inventory [{}]: {}", Describe(actor), slot, names.empty() ? "-" : names);
    }
    if (!logging)
        return;
    // Which of the follower's spells the AI did not list, and their
    // magicka at the moment, since a cost above the pool is the first guess
    // at the filter that kept a pinned Chain Lightning out (03:25).
    std::string missing;
    const auto consider = [&](RE::SpellItem *spell) {
        if (spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell && !listed.contains(spell))
            missing += (missing.empty() ? "" : ", ") + std::string(NameOr(spell, "?")) + " (" +
                       std::to_string(static_cast<int>(spell->CalculateMagickaCost(actor))) + ")";
    };
    ForEachSpell(actor, consider);
    auto *owner = actor->AsActorValueOwner();
    log::pins.debug("{} combat inventory left out: {} -- magicka {:.0f}/{:.0f}", Describe(actor),
                    missing.empty() ? "nothing" : missing,
                    owner ? owner->GetActorValue(RE::ActorValue::kMagicka) : 0.0f,
                    owner ? owner->GetPermanentActorValue(RE::ActorValue::kMagicka) : 0.0f);
}

} // namespace

std::string CombatEntryClass(const RE::CombatInventoryItem *entry)
{
    if (!entry)
        return "none";
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(entry);
    std::scoped_lock lock(g_pinMutex);
    const auto it = g_classNames.find(vtable);
    return it != g_classNames.end() ? it->second : fmt::format("vtable {:X}", vtable);
}

// Mark the scanned items and spells that are pinned, and those the AI is
// kept from, for the panel's cells; and drop any pin for something the
// scans did not find: sold, dropped, the last arrow shot. The watchdog
// catches that case on its own, but there is no reason to leave a dead pin
// for it to find.
void MarkPins(RE::Actor *actor, std::vector<InventoryItem> &items, std::vector<MagicEntry> &magic)
{
    std::scoped_lock lock(g_pinMutex);
    // Which row a ban marks, which a pin marks and why a row is set aside
    // are core's (core/Marks.h, tested); this reads the rows and writes
    // the marks.
    if (const auto bans = g_bans.find(actor->GetFormID()); bans != g_bans.end())
    {
        for (auto &item : items)
            item.banned = ft::BansRow(bans->second, item.form, item.variant);
        for (auto &entry : magic)
            entry.banned = ft::BansRow(bans->second, entry.form, {});
    }
    const auto it = g_pins.find(actor->GetFormID());
    if (it == g_pins.end() || it->second.empty())
        return;
    auto &pins = it->second;
    const std::vector<Pin> asPlanned = pins;
    const bool dualWield = DualWieldAllowed(actor);

    // The tooltip's reason: the pins in the way, one per line, "Firebolt
    // is pinned". Which hand or slot is plain from the table itself.
    const auto why = [&](const std::vector<Pin> &shadowing) {
        std::string lines;
        for (const Pin &pin : shadowing)
        {
            const auto *holder = RE::TESForm::LookupByID(pin.thing.form);
            const std::string name = NameOr(holder, ft::i18n::Tr("Something"));
            lines += (lines.empty() ? "" : "\n") + ft::i18n::TrFormat("{} is pinned", name);
        }
        return lines;
    };

    // The detail page's Equipped row is built by the scan, before the pins
    // are known; the pin glyph goes on it here.
    const auto pinGlyph = [](std::vector<SheetSection> &detail) {
        for (auto &section : detail)
            for (auto &row : section.rows)
                if (row.equipped)
                    row.icon2 = kGlyphPin;
    };

    // The item rows as the marking reads them, for which row a pin marks.
    std::vector<ft::RowFacts> rows;
    rows.reserve(items.size());
    for (const auto &item : items)
        rows.push_back({item.form, item.variant, true, item.worn, item.equippedLeft, item.equippedRight});
    const auto mark = [&](const ft::RowFacts &row, bool &left, bool &right, bool &aside, std::string &asideBy,
                          bool &whole, std::vector<SheetSection> &detail) {
        if (const Pin *pin = ft::PinOfRow(pins, row, rows))
        {
            left = Overlap(pin->hands, Hand::Left);
            right = Overlap(pin->hands, Hand::Right);
            whole = pin->hands == Hand::None;
            pinGlyph(detail);
            return;
        }
        auto *thing = RE::TESForm::LookupByID(row.form);
        if (!thing)
            return;
        // A one-hander beside a one-hander pinned in either hand, where the
        // style forbids two: greyed, and the reason on the name. Its cells
        // still take a click -- into the other hand, and the pinned one
        // comes off (Wear).
        const ft::RowAside set = ft::RowAsideOf(asPlanned, DescribeHoldable(actor, thing, row.variant), dualWield);
        aside = set.aside;
        if (set.cannotDualWield)
            asideBy = ft::i18n::Tr("Cannot dual wield");
        else if (set.aside)
            asideBy = why(set.shadowing);
    };
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        auto &item = items[i];
        mark(rows[i], item.pinnedLeft, item.pinnedRight, item.setAside, item.asideBy, item.pinned, item.detail);
    }
    for (auto &entry : magic)
    {
        ft::RowFacts row;
        row.form = entry.form;
        row.item = false;
        mark(row, entry.pinnedLeft, entry.pinnedRight, entry.setAside, entry.asideBy, entry.pinned, entry.detail);
    }
}

namespace
{

// Put a spell in a hand -- Left, Right, or None for the engine's choice --
// unless it is there already. The engine's item equip is a no-op for an
// item already worn; its spell equip is not, and each call plays the equip
// sound, so the panel and the watchdog together could sound several times
// for one pin. Returns whether anything was done.
bool EquipSpellIn(RE::Actor *actor, RE::SpellItem *spell, Hand hand)
{
    auto *manager = RE::ActorEquipManager::GetSingleton();
    if (!manager || !actor || !spell)
        return false;
    const auto &data = actor->GetActorRuntimeData();
    const bool left = data.selectedSpells[RE::Actor::SlotTypes::kLeftHand] == spell;
    const bool right = data.selectedSpells[RE::Actor::SlotTypes::kRightHand] == spell;
    const bool already = hand == Hand::Left ? left : hand == Hand::Right ? right : (left || right);
    if (already)
        return false;
    manager->EquipSpell(actor, spell, hand == Hand::None ? nullptr : HandSlot(hand));
    return true;
}

} // namespace

void WatchCombatScores()
{
    // Every entry class that can hold a hand: the weapon kinds, and the
    // spell entry for each kind of caster the AI has. Potions, scrolls and
    // shouts take no hand and are never kept from it.
    struct Named
    {
        const std::array<REL::VariantID, 1> *id;
        const char *what;
    };
    const Named classes[] = {
        {&RE::VTABLE_CombatInventoryItemMelee, "melee weapons"},
        {&RE::VTABLE_CombatInventoryItemRanged, "bows and crossbows"},
        {&RE::VTABLE_CombatInventoryItemShield, "shields"},
        {&RE::VTABLE_CombatInventoryItemOneHandedBlock, "one-handed blocking"},
        {&RE::VTABLE_CombatInventoryItemTorch, "torches"},
        {&RE::VTABLE_CombatInventoryItemStaff, "staves"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterOffensive_, "attack spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterRestore_, "healing spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterWard_, "wards"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterArmor_, "armour spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterSummon_, "summons"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterBoundItem_, "bound weapons"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterCloak_, "cloaks"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterInvisibility_, "invisibility"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterLight_, "light spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterDisarm_, "disarm spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterParalyze_, "paralysis"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterReanimate_, "reanimation"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterStagger_, "stagger spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterTargetEffect_,
         "target-effect spells"},
        {&RE::VTABLE_CombatInventoryItemMagicT_CombatInventoryItemMagic_CombatMagicCasterScript_, "scripted spells"},
    };
    for (const Named &named : classes)
    {
        const REL::Relocation<std::uintptr_t> table{(*named.id)[0]};
        WatchScoresIn(table.address(), named.what);
    }
}

void KeepPins(const std::vector<RE::Actor *> &followers)
{
    EnforcePins(followers);
    for (auto *follower : followers)
        ProbeCombatInventory(follower);
}

namespace
{

// One request against the book, on the game thread: the panel's task and
// the rules' tick both come here. False when a pin is refused, so a rule's
// refused pin is not reported done.
// Ready a thing in its hands: the only copy moving across comes off the
// other hand first, or the engine, finding none free, conjures a second
// (02:05, the doubled dagger).
void PutOn(RE::Actor *actor, RE::TESForm *thing, Hand hands, const std::optional<ft::ItemVariant> &variant,
           const void *row, By by, bool moving)
{
    if (moving)
        UnequipForm(actor, thing, Without(Hand::Both, hands), true, variant);
    EquipPinned(actor, thing, hands, true, variant, row, by);
}

bool Wear(RE::Actor *actor, RE::TESForm *thing, WearRequest request, Hand hand, By by, Layer layer,
          const std::optional<ft::ItemVariant> &variant = std::nullopt, const void *row = nullptr)
{
    const bool fromPanel = by == By::Player;
    const ft::ActorId id = actor->GetFormID();
    const Holdable described = DescribeHoldable(actor, thing, variant);
    Hand hands = HandsFor(described.grip, hand);
    if (request == WearRequest::Pin && !Pinnable(described))
    {
        // Neither the panel nor the rules offer this; a pin is a promise the
        // AI would not keep, and it is refused here too rather than
        // half-kept as an equip without a pin.
        log::pins.warn("{} {} cannot be pinned: above the follower's skill, the AI would not choose it",
                       Describe(actor), log::NameOf(thing));
        return false;
    }
    // One weapon cannot be in both hands. Asked to move their only copy to
    // the other hand, take it out of the first; otherwise the engine's
    // equip, finding none free, conjures a second (02:05, the doubled
    // dagger). Two in the bag may go one per hand.
    bool moving = false;
    if ((request == WearRequest::Pin || request == WearRequest::Equip) && thing->Is(RE::FormType::Weapon) &&
        (hands == Hand::Left || hands == Hand::Right))
    {
        // Asked of the variant, count and hand both: the one tempered dagger
        // moves across though three plain ones stay in the bag, and the
        // tempered one clicked right while a plain one is in the left is not
        // a move at all.
        const Hand other = Without(Hand::Both, hands);
        auto *object = thing->As<RE::TESBoundObject>();
        if (object && Worn(actor, object, other, variant))
            moving = described.count < 2;
    }

    // A ban takes the whole thing off, whichever hands it is in.
    const Hand reach = described.grip == Grip::None ? Hand::None : Reach(described.grip);
    if (request == WearRequest::Ban || request == WearRequest::Unban)
        hands = reach;

    // Where the combat style forbids dual wielding, a one-hander into one
    // hand displaces a one-hander PINNED in the other (core/Loadout.h,
    // Conflicts): its pin goes, and since the engine's equip of one hand
    // leaves the other alone, the weapon is taken off below as well.
    const bool dualWield = DualWieldAllowed(actor);
    const char *const who = fromPanel ? "player" : "rule";
    {
        std::scoped_lock lock(g_pinMutex);
        auto &pins = g_pins[id];
        ft::Layers &layers = g_layers[id];
        if (!fromPanel && request == WearRequest::Pin)
        {
            const auto bans = g_bans.find(id);
            if (bans != g_bans.end() && IsBanned(bans->second, described))
            {
                std::vector<log::Field> fields = ItemFields(described.form, variant, hands, who);
                fields.emplace_back("inCombat", layers.fight.fighting);
                log::pins.event(log::Level::Info, "ban.overridden", actor, fields,
                                "{} a rule pins banned {} -- the pin holds while it lasts", Describe(actor),
                                log::NameOf(thing));
            }
        }
        // What the request does to the books is core's (Layers::Apply);
        // the bans are the game side's own list. The panel's word is the
        // new normal: the same change goes into the player's own book and,
        // mid-fight, into the ones remembered for after it, so the
        // player's pin is what comes back, not the one it replaced. A
        // rule's pin goes over what lies beneath its layer and lasts while
        // its rule holds.
        const auto bookRequest = request == WearRequest::Pin     ? PinRequest::Pin
                                 : request == WearRequest::Equip ? PinRequest::Equip
                                                                 : PinRequest::Ban;
        if (request != WearRequest::Unban && request != WearRequest::Unequip)
        {
            ApplyToBook(actor, layers, pins, layer, bookRequest, described, hands, moving, dualWield, who);
        }
        if (request == WearRequest::Ban)
            Ban(g_bans[id], described.form, described.variant);
        else if (request == WearRequest::Unban)
            Unban(g_bans[id], described.form, described.variant);
        g_refusedLogged.clear();
        // The book changed: a violation of what it holds now is news.
        ClearReports(g_pinsEnforced, id);
        ClearReports(g_bansEnforced, id);
    }

    const std::string name = NameOr(thing, "?");
    // Where the style forbids two, a one-hander into one hand takes the
    // one-hander out of the other, pinned (its pin went above) or merely
    // equipped: the engine's equip of this hand leaves the other as it
    // was, and the follower would stand with a weapon in each. The only
    // copy moving across is not this (WouldDualWield).
    if (!dualWield && (request == WearRequest::Pin || request == WearRequest::Equip) &&
        (hands == Hand::Left || hands == Hand::Right))
    {
        const Hand other = Without(Hand::Both, hands);
        if (auto *held = actor->GetEquippedObject(other == Hand::Left))
        {
            const Holdable inOther = DescribeHoldable(actor, held);
            if (WouldDualWield(described, &inOther))
            {
                log::pins.info("{} {} comes off the {} hand: the combat style does not dual wield", Describe(actor),
                               log::NameOf(held), other == Hand::Left ? "left" : "right");
                UnequipForm(actor, held, other, true);
            }
        }
    }
    switch (request)
    {
    case WearRequest::Equip:
        log::pins.event(log::Level::Info, "equip.applied", actor, ItemFields(described.form, variant, hands, who),
                        "{} told to ready {}{} (not pinned)", Describe(actor), name, HandTag(hands));
        PutOn(actor, thing, hands, variant, row, by, moving);
        break;
    case WearRequest::Unequip:
        log::pins.info("{} told to put away {}{}", Describe(actor), name, HandTag(hands));
        UnequipForm(actor, thing, hands, true, variant);
        break;
    case WearRequest::Ban:
        log::pins.event(log::Level::Info, "ban.applied", actor, ItemFields(described.form, variant, Hand::None, who),
                        "{} told never to use {} (banned)", Describe(actor), name);
        TakeOffEverywhere(actor, thing, described, true);
        break;
    case WearRequest::Unban:
        log::pins.event(log::Level::Info, "ban.released", actor, ItemFields(described.form, variant, Hand::None, who),
                        "{} may use {} again (ban lifted)", Describe(actor), name);
        break;
    case WearRequest::Pin:
        log::pins.event(log::Level::Info, "pin.applied", actor, ItemFields(described.form, variant, hands, who),
                        "{} told to ready {}{} (pinned, by the {})", Describe(actor), name, HandTag(hands), who);
        PutOn(actor, thing, hands, variant, row, by, moving);
        // Which hand a weapon or spell lands in is the AI's call as much
        // as ours: say what was asked and where it went, so the rule can
        // be read off the log.
        if (thing->Is(RE::FormType::Weapon))
        {
            log::pins.debug("{} weapon {} asked {} -- now left {} right {}", Describe(actor), name,
                            static_cast<int>(hands), actor->GetEquippedObject(true) == thing,
                            actor->GetEquippedObject(false) == thing);
        }
        if (auto *spell = thing->As<RE::SpellItem>())
        {
            const auto *slot = spell->GetEquipSlot();
            const auto &data = actor->GetActorRuntimeData();
            log::pins.debug("{} spell {} asked {} -- record slot {:06X} -- now left {} right {} -- {}", Describe(actor),
                            name, static_cast<int>(hands), slot ? slot->GetFormID() : 0,
                            data.selectedSpells[RE::Actor::SlotTypes::kLeftHand] == spell,
                            data.selectedSpells[RE::Actor::SlotTypes::kRightHand] == spell, CasterState(actor));
        }
        if (thing->Is(RE::FormType::Shout))
            log::pins.debug("{} shout {} -- {}", Describe(actor), name, CasterState(actor));
        break;
    }

    // Redraw them now. The Creation Kit wiki, on EquipItem: armour
    // equipped while a menu holds the actor "will not be visible ...
    // until the dialogue is ended" unless the model is refreshed
    // straight after -- which is this call, the one SKSE's
    // QueueNiNodeUpdate wraps.
    actor->Update3DModel();

    // NOT applied here: the item's enchantment. The equip path applies it
    // on the actor's next update, which the frozen clock withholds, so
    // the Skills tab shows the change only once the panel has closed and
    // time has run. Applying it here as well (UpdateArmorAbility) put
    // robes of Destruction at -34% instead of -17%: the engine's own
    // application still came, on top. Deferred it stays.
    return true;
}

} // namespace

bool WearNow(RE::Actor *actor, std::uint32_t form, WearRequest request, Hand hand,
             const std::optional<ft::ItemVariant> &variant)
{
    auto *thing = actor ? RE::TESForm::LookupByID(form) : nullptr;
    return thing && Wear(actor, thing, request, hand, By::Rule, Layer::Normal, variant);
}

std::vector<Pin> WornAsPins(RE::Actor *actor)
{
    std::vector<Pin> pins;
    if (!actor)
        return pins;
    const auto add = [&](RE::TESForm *form, const std::optional<ft::ItemVariant> &variant, Hand hand) {
        Holdable thing = DescribeHoldable(actor, form, variant);
        // A two-hander reads from both hands and is one thing in both.
        for (Pin &pin : pins)
        {
            if (pin.thing.form == thing.form && ft::SameVariant(pin.thing.variant, thing.variant))
            {
                pin.hands = Hand::Both;
                return;
            }
        }
        pins.push_back({std::move(thing), hand});
    };
    for (const Hand hand : {Hand::Left, Hand::Right})
    {
        RE::TESForm *held = actor->GetEquippedObject(hand == Hand::Left);
        if (!held)
            continue;
        std::optional<ft::ItemVariant> variant;
        if (auto *object = held->As<RE::TESBoundObject>(); object && !held->Is(RE::FormType::Spell))
            variant = VariantOf(WornList(actor, object, hand));
        add(held, variant, hand);
    }
    if (auto *changes = actor->GetInventoryChanges(); changes && changes->entryList)
    {
        for (auto *entry : *changes->entryList)
        {
            if (!entry || !entry->object || !entry->object->IsArmor() || !entry->IsWorn())
                continue;
            // A shield is worn armour to the engine and already in the left
            // hand above; taken again here, the two-hander's merge made it
            // held in both, and a right hand's Unequip fired on it forever.
            const RE::FormID id = entry->object->GetFormID();
            if (std::any_of(pins.begin(), pins.end(), [id](const Pin &pin) { return pin.thing.form == id; }))
                continue;
            add(entry->object, VariantOf(WornList(actor, entry->object, Hand::None)), Hand::None);
        }
    }
    if (auto *ammo = actor->GetCurrentAmmo())
        add(ammo, std::nullopt, Hand::None);
    return pins;
}

void RequestWear(ft::ActorId id, std::uint32_t form, WearRequest request, Hand hand,
                 std::optional<ft::ItemVariant> variant, const void *row)
{
    auto *task = SKSE::GetTaskInterface();
    if (!task)
        return;
    // Queued to the game thread and run there once. The panel is open while
    // this is clicked, and with FreezeTimeOnMenu the tick is held, so the
    // task also republishes their view: the cell answers now rather than when
    // the panel closes.
    task->AddTask([id, form, request, hand, variant = std::move(variant), row]() {
        auto *actor = RE::TESForm::LookupByID<RE::Actor>(id);
        auto *thing = RE::TESForm::LookupByID(form);
        if (!actor || !thing)
            return;
        Wear(actor, thing, request, hand, By::Player, Layer::Normal, variant, row);
        // The page the panel is on, at once: the clock is frozen while it is
        // open, so the tick's own refresh is held and the cell would
        // otherwise answer only when the panel closed.
        RefreshShownPage();
    });
}

void RequestWearAll(ft::ActorId id, std::vector<WearTarget> targets, WearRequest request)
{
    auto *task = SKSE::GetTaskInterface();
    if (!task || targets.empty())
        return;
    task->AddTask([id, targets = std::move(targets), request]() {
        auto *actor = RE::TESForm::LookupByID<RE::Actor>(id);
        if (!actor)
            return;
        for (const WearTarget &target : targets)
            if (auto *thing = RE::TESForm::LookupByID(target.form))
                Wear(actor, thing, request, Hand::None, By::Player, Layer::Normal, target.variant, nullptr);
        RefreshShownPage();
    });
}

std::vector<ft::PinEntry> PlayerPinsOf(ft::ActorId id)
{
    std::scoped_lock lock(g_pinMutex);
    std::vector<ft::PinEntry> entries;
    if (const auto it = g_layers.find(id); it != g_layers.end())
        for (const Pin &pin : it->second.Saved())
            entries.push_back({pin.thing.form, pin.thing.variant, pin.hands});
    return entries;
}

void AdoptPins(RE::Actor *actor, const std::vector<ft::PinEntry> &pins)
{
    if (!actor || pins.empty())
        return;
    std::scoped_lock lock(g_pinMutex);
    auto &book = g_pins[actor->GetFormID()];
    ft::Layers &layers = g_layers[actor->GetFormID()];
    for (const ft::PinEntry &entry : pins)
    {
        auto *thing = RE::TESForm::LookupByID(entry.form);
        if (!thing)
        {
            log::pins.warn("{} saved pin {:08X} names nothing in this game -- forgotten", Describe(actor), entry.form);
            continue;
        }
        const std::string name = NameOr(thing, "?");
        const Holdable described = DescribeHoldable(actor, thing, entry.variant);
        // Carried, not worn. The watchdog puts it back on when they are
        // next managed, which is what a pin is for; demanding it be worn
        // here forgot the pin of anyone who had sheathed or swapped since
        // the save.
        const bool has = StillCarried(actor, thing, entry.variant);
        if (!has || !Pinnable(described))
        {
            log::pins.warn("{} saved pin on {}{} ({}) does not hold -- {} -- forgotten", Describe(actor), name,
                           HandTag(entry.hands), ft::VariantText(entry.variant),
                           !has ? "no longer carried" : "cannot be pinned");
            continue;
        }
        // The player's own, as saved: in force, and in the book the idle
        // rules' pins lie over.
        layers.Adopt(book, described, entry.hands);
        log::pins.event(log::Level::Info, "pin.applied", actor,
                        ItemFields(entry.form, entry.variant, entry.hands, "save"), "{} saved pin on {}{} taken back",
                        Describe(actor), name, HandTag(entry.hands));
    }
}

void AdoptBans(RE::Actor *actor, const Bans &bans)
{
    if (!actor || bans.empty())
        return;
    std::scoped_lock lock(g_pinMutex);
    auto &book = g_bans[actor->GetFormID()];
    for (const Banned &ban : bans)
    {
        auto *thing = RE::TESForm::LookupByID(ban.form);
        if (!thing)
        {
            log::pins.warn("{} saved ban {:08X} names nothing in this game -- forgotten", Describe(actor), ban.form);
            continue;
        }
        // Carried, as a pin asks it: a row of the variant it names, any
        // copy of the form where it names none.
        const bool present = StillCarried(actor, thing, ban.variant);
        if (!present)
        {
            log::pins.warn("{} saved ban on {} -- no longer carried -- forgotten", Describe(actor), log::NameOf(thing));
            continue;
        }
        if (Ban(book, ban.form, ban.variant))
            log::pins.event(log::Level::Info, "ban.applied", actor,
                            ItemFields(ban.form, ban.variant, Hand::None, "save"), "{} saved ban on {} taken back",
                            Describe(actor), log::NameOf(thing));
    }
}

void ForgetPins()
{
    std::scoped_lock lock(g_pinMutex);
    g_pins.clear();
    g_bans.clear();
    g_layers.clear();
    g_refusedLogged.clear();
    g_pinsEnforced.clear();
    g_bansEnforced.clear();
}

bool PinNow(RE::Actor *actor, std::uint32_t form, Hand hand, Layer layer, const std::optional<ft::ItemVariant> &variant)
{
    auto *thing = RE::TESForm::LookupByID(form);
    if (!actor || !thing)
        return false;
    // A variant must have a row in the bag: the snapshot said so, and this is
    // the check for one that left between the snapshot and now.
    if (variant)
    {
        auto *object = thing->As<RE::TESBoundObject>();
        if (object && CountVariant(actor, object, variant) <= 0)
            return false;
    }
    // An either-hand thing asked for both hands is pinned once in each; the
    // book's AddPin joins the two. Everything else takes the hands its
    // record gives it, whatever was asked.
    if (hand == Hand::Both && DescribeHoldable(actor, thing).grip == Grip::Either)
    {
        const bool left = Wear(actor, thing, WearRequest::Pin, Hand::Left, By::Rule, layer, variant);
        const bool right = Wear(actor, thing, WearRequest::Pin, Hand::Right, By::Rule, layer, variant);
        return left && right;
    }
    return Wear(actor, thing, WearRequest::Pin, hand, By::Rule, layer, variant);
}

void ReleaseKind(RE::Actor *actor, Kind kind, Layer layer, Hand hands, BodyPart part)
{
    if (!actor)
        return;
    // The pins of that kind -- in those hands, on that part, when named --
    // taken out of the book first so the watchdog and the score hook see
    // them gone, then taken off. A two-hander's pin holds both hands and
    // goes with either.
    std::vector<Pin> released;
    // Which of them are still held beneath the rule's layer: the player's,
    // overridden while the rule holds rather than let go.
    std::vector<bool> overridden;
    {
        std::scoped_lock lock(g_pinMutex);
        const ft::ActorId id = actor->GetFormID();
        // No book is an empty one: the player has none, and their "none"
        // still takes the kind off below (2026-09-18: it returned here, and
        // a Combat end rule's unequip did nothing).
        std::vector<Pin> none;
        const auto it = g_pins.find(id);
        // A Normal unequip changes the player's own book, as a Normal pin
        // does; a rule's leaves it, and what it let go comes back when the
        // rule no longer holds (LapsePins).
        ft::Layers &layers = g_layers[id];
        released = layers.Release(it != g_pins.end() ? it->second : none, layer, kind, hands, part);
        const std::vector<Pin> *beneath = layers.Beneath(layer);
        for (const Pin &pin : released)
            overridden.push_back(beneath && FindPin(*beneath, pin.thing.form, pin.thing.variant));
        g_refusedLogged.clear();
        ClearReports(g_pinsEnforced, id);
    }
    for (std::size_t r = 0; r < released.size(); ++r)
    {
        const Pin &pin = released[r];
        auto *thing = RE::TESForm::LookupByID(pin.thing.form);
        if (!thing)
            continue;
        std::vector<log::Field> fields = ItemFields(pin.thing.form, pin.thing.variant, pin.hands, "rule");
        if (overridden[r])
        {
            fields.emplace_back("overriddenByFormId", log::Id(0));
            fields.emplace_back("overriddenByName", "nothing: the AI decides");
            log::pins.event(log::Level::Info, "pin.overridden", actor, fields,
                            "{} a rule lets go of {}{} while it holds -- the AI decides again", Describe(actor),
                            log::NameOf(thing), HandTag(pin.hands));
        }
        else
        {
            fields.emplace_back("reason", "a rule let go; the AI decides again");
            log::pins.event(log::Level::Info, "pin.released", actor, fields,
                            "{} told to let go of {}{} -- the AI decides again", Describe(actor), log::NameOf(thing),
                            HandTag(pin.hands));
        }
        UnequipForm(actor, thing, pin.hands, true, pin.thing.variant);
    }
    // And whatever of the kind is on, pinned or not: an unequip is an
    // unequip. The AI decides again from empty, as it does after the pins.
    // A weapon or a spell by the hands named; the arrows in the quiver;
    // the armour worn on the part named.
    bool bared = false;
    const auto off = [&](RE::TESForm *thing, Hand hand) {
        if (!thing)
            return;
        UnequipForm(actor, thing, hand, true);
        bared = true;
    };
    switch (kind)
    {
    case Kind::Weapon:
    case Kind::Spell:
        for (const Hand hand : {Hand::Left, Hand::Right})
        {
            if (hands != Hand::None && !Overlap(hands, hand))
                continue;
            RE::TESForm *held = actor->GetEquippedObject(hand == Hand::Left);
            if (held && held->Is(RE::FormType::Spell) == (kind == Kind::Spell))
                off(held, hand);
        }
        break;
    case Kind::Ammo:
        off(actor->GetCurrentAmmo(), Hand::None);
        break;
    case Kind::Armor:
        if (auto *changes = actor->GetInventoryChanges(); changes && changes->entryList)
        {
            // Described as the book describes it, so a shield is the weapon
            // it is to the rules and stays for the left hand's own unequip.
            std::vector<RE::TESForm *> worn;
            for (auto *entry : *changes->entryList)
                if (entry && entry->object && entry->object->IsArmor() && entry->IsWorn() &&
                    ft::UnequipReaches(kind, Hand::None, part, {DescribeHoldable(actor, entry->object), Hand::None}))
                    worn.push_back(entry->object);
            for (RE::TESForm *piece : worn)
                off(piece, Hand::None);
        }
        break;
    default:
        break;
    }
    if (!released.empty() || bared)
        actor->Update3DModel();
}

void LapsePins(RE::Actor *actor, ft::Moment list, const ft::Wants &wants)
{
    if (!actor)
        return;
    const ft::ActorId id = actor->GetFormID();
    const bool dualWield = DualWieldAllowed(actor);
    bool fighting = false;
    Settled settled;
    {
        std::scoped_lock lock(g_pinMutex);
        // Whose pins are the list's to let go, and against which book, is
        // core's (Layers::Lapse).
        ft::Layers &layers = g_layers[id];
        fighting = layers.fight.fighting;
        const auto lapsed = layers.Lapse(g_pins[id], list == ft::Moment::Combat, wants, dualWield);
        if (!lapsed || !lapsed->Changed())
            return;
        settled = *lapsed;
        ClearReports(g_pinsEnforced, id);
        // Put back below or by the watchdog, and said as pin.restored: not
        // a promise broken.
        for (const Pin &restored : settled.restored)
            FirstReport(g_pinsEnforced, {id, restored.thing.form, restored.hands});
        ReportSettled(actor, settled, Lapsed::Rule);
    }
    // When the watchdog would (core's PutBackNow): at once, but for a hand
    // pin while one of our casts has the hand, which the watchdog puts
    // back when the cast is over.
    const bool casting = IsMidCast(actor);
    for (const Pin &pin : settled.restored)
        if (auto *thing = RE::TESForm::LookupByID(pin.thing.form); thing && PutBackNow(pin, false, fighting, casting))
            EquipPinned(actor, thing, pin.hands, false, pin.thing.variant);
}

// --- refusing the engine's equips against the pins -------------------------
//
// Out of combat the engine chooses equipment by a routine nobody has found:
// the best weapon when a fight ends, the default outfit on a cell change, a
// better arrow when one is picked up (dev/RESEARCH.md 7). What it chooses
// is not reachable; what it DOES is, because every choice lands in
// ActorEquipManager::EquipObject, the same function Papyrus EquipItem and
// our own pins call. So the choice is refused where it lands: an equip we
// did not make, of a thing that would take a hand or a slot a pin holds,
// returns without doing anything. The engine tries again, and is refused
// again, silently after the first line. Follower Equip Control has shipped
// this for weapons, shields and ammunition; here it is every pin.
//
// A function-entry detour, through Microsoft Detours: CommonLibSSE's
// trampoline write_branch overwrites an existing jump or call and keeps
// nothing, so it cannot hook a function's first bytes.
namespace
{

using EquipObjectFn = void (*)(RE::ActorEquipManager *, RE::Actor *, RE::TESBoundObject *, RE::ExtraDataList *,
                               std::uint32_t, const RE::BGSEquipSlot *, bool, bool, bool, bool);
using EquipSpellFn = void (*)(RE::ActorEquipManager *, RE::Actor *, RE::SpellItem *, const RE::BGSEquipSlot *);
using EquipShoutFn = void (*)(RE::ActorEquipManager *, RE::Actor *, RE::TESShout *);
EquipObjectFn g_equipObject = nullptr;
EquipSpellFn g_equipSpell = nullptr;
EquipShoutFn g_equipShout = nullptr;

// Would this equip, which is not ours, break a pin or a ban? The rule is
// core's (RefusesEngineEquip, tested against the simulated engine); a ban
// refuses outright. Two things pass: a bound weapon, the conjuration in
// progress, since refusing it ends the spell they are casting (Follower
// Equip Control found this the hard way) and the score hook keeps the AI
// from choosing the spell for a pinned hand anyway; and the spell or shout
// a record of ours is casting, whose equip is the package's on our behalf
// -- a rule may cast a banned spell, and a cast borrows a pinned hand.
// One function for an item, a spell and a shout: the AI, a script and a
// package all reach the same three engine entries, and a spell ban was a
// fight between a mod's script and the watchdog until the spell entry was
// detoured too (Megara's Heal Other, 2026-09-11).
// The bag as the engine's own equip sees it, for an equip naming no list:
// the copies in the entry's order, the listless remainder first. What
// EnginePick walks.
std::vector<VariantInBag> VariantsInBag(RE::Actor *actor, RE::TESBoundObject *object,
                                        std::vector<RE::ExtraDataList *> &lists)
{
    const Bag bag = ViewBag(actor, object);
    std::vector<VariantInBag> copies = ft::CopiesForEngine(bag.view);
    lists = bag.lists;
    // The plain stack, when the core put it first, is the null list.
    if (copies.size() > lists.size())
        lists.insert(lists.begin(), nullptr);
    return copies;
}

// `extra` is the copy the engine reached for, or null for the form with
// the copy left to the engine -- the combat AI's equips, whose list is by
// form. Ours is only to gatekeep the pins and the bans. An equip naming a
// list is judged by that copy. One naming none is given the copy the
// engine would itself have reached with the banned copies left out of
// its pool (EnginePick, core, tested): the engine's own order, less the
// bans, and nothing chosen by us. When that pool is empty -- every copy
// banned, or every allowed one already worn -- the request goes on as it
// came, judged as the plain copy, and whatever the engine then does the
// watchdog answers.
bool Refused(RE::Actor *actor, RE::TESForm *form, RE::ExtraDataList *&extra, const RE::BGSEquipSlot *slot)
{
    // Out of the player's service the book waits, kept, and the engine
    // dresses them as it likes until they rejoin (Pins.h).
    if (!actor->IsPlayerTeammate() || !IsOnRosterCached(actor->GetFormID()) || IsOurCast(actor, form->GetFormID()))
        return false;
    // A staff a rule is casting holds the hands until it has gone off: a
    // package's cast has the AI out of them (IgnoreCombat), and a hand's
    // has only this. A bound weapon passes, as below.
    if (IsMidHandCast(actor) && (form->IsWeapon() || form->Is(RE::FormType::Spell) || form->Is(RE::FormType::Light) ||
                                 (form->IsArmor() && form->As<RE::TESObjectARMO>()->IsShield())))
    {
        if (const auto *weapon = form->As<RE::TESObjectWEAP>(); !weapon || !weapon->IsBound())
        {
            log::pins.debug("{} the engine equips {} while a staff is being cast -- refused", Describe(actor),
                            log::NameOf(form));
            return true;
        }
    }
    std::scoped_lock lock(g_pinMutex);
    static const std::vector<Pin> kNoPins;
    static const Bans kNoBans;
    const auto pinsIt = g_pins.find(actor->GetFormID());
    const auto bansIt = g_bans.find(actor->GetFormID());
    const std::vector<Pin> &pins = pinsIt == g_pins.end() ? kNoPins : pinsIt->second;
    const Bans &bans = bansIt == g_bans.end() ? kNoBans : bansIt->second;
    if (pins.empty() && bans.empty())
        return false;
    // The copy the engine reached for, by the variant on its list; with no
    // list, the form, whichever variant. A spell or a shout has none.
    const bool equipment = form->IsWeapon() || form->IsArmor() || form->IsAmmo() || form->Is(RE::FormType::Light);
    auto *object = equipment ? form->As<RE::TESBoundObject>() : nullptr;
    Holdable thing = DescribeHoldable(actor, form, extra ? std::optional(VariantOf(extra)) : std::nullopt);
    const Hand into = SlotHand(slot);
    log::pins.debug("{} the engine equips {}{} ({})", Describe(actor), log::NameOf(form), HandTag(into),
                    CopyText(thing.variant));
    if (object && !pins.empty())
    {
        // The incumbent first: a copy of a pinned variant worn where this
        // equip is aimed. An equip that names no list, or names another copy
        // of the same variant, is a no-op to the pin's purpose, and is refused so
        // the engine's own pick cannot displace the incumbent with a plain
        // copy and set the watchdog flapping. The incumbent's own list is
        // the engine re-equipping what is there, and passes. The other
        // hand is not a no-op and goes on below.
        for (const Pin &pin : pins)
        {
            if (pin.thing.form != thing.form)
                continue;
            const bool here = pin.hands == Hand::None ? into == Hand::None : Overlap(pin.hands, into);
            if (!here)
                continue;
            // A pin on the form, whichever variant: any copy of it worn
            // there is the incumbent, and any other copy a no-op.
            RE::ExtraDataList *incumbent = pin.thing.variant
                                               ? WornVariantList(actor, object, *pin.thing.variant, pin.hands)
                                               : WornList(actor, object, pin.hands);
            if (!incumbent)
                continue;
            if (extra == incumbent)
                return false;
            if (!extra || SameVariant(VariantOf(extra), pin.thing.variant))
            {
                log::pins.debug("{} the engine equips {}{} over its pinned incumbent -- kept in place", Describe(actor),
                                log::NameOf(form), HandTag(into));
                return true;
            }
        }
    }
    if (!extra && object && !bans.empty())
    {
        std::vector<RE::ExtraDataList *> lists;
        const std::vector<VariantInBag> copies = VariantsInBag(actor, object, lists);
        if (const auto pick = EnginePick(copies, bans, thing.form))
        {
            // The engine's own first choice, a plain copy, needs no list
            // named: it reaches for one itself. A named copy goes by its
            // list.
            extra = lists[*pick];
            thing.variant = copies[*pick].variant;
            if (extra)
                log::pins.debug("{} the engine's pick for {}{} minus the bans: a row of another variant ({})",
                                Describe(actor), log::NameOf(form), HandTag(into), CopyText(thing.variant));
        }
    }
    const Refusal refusal = RefusesEngineEquip(pins, bans, thing, into, DualWieldAllowed(actor));
    if (!refusal)
        return false;
    if (refusal.why != Refusal::Why::Banned)
        if (const auto *weapon = form->As<RE::TESObjectWEAP>(); weapon && weapon->IsBound())
            return false;
    const std::string copy = CopyText(thing.variant);
    if (g_refusedLogged.insert(fmt::format("{:08X} {:08X} {}", actor->GetFormID(), form->GetFormID(), copy)).second)
    {
        if (refusal.why == Refusal::Why::Banned)
            log::pins.warn("{} the engine would equip banned {} ({}) -- refused ({})", Describe(actor),
                           log::NameOf(form), copy, actor->IsInCombat() ? "in combat" : "out of combat");
        else
        {
            const auto *held = RE::TESForm::LookupByID(refusal.pin->thing.form);
            const char *why = refusal.why == Refusal::Why::OneCopy    ? "one copy cannot fill both hands"
                              : refusal.why == Refusal::Why::OtherPin ? "another pin holds that hand"
                                                                      : "a pin holds the hand or slot";
            log::pins.warn("{} the engine would equip {}{} ({}) over pinned {}{} ({}) -- refused: {} ({})",
                           Describe(actor), log::NameOf(form), HandTag(HandsFor(thing.grip, into)), copy,
                           log::NameOf(held), HandTag(refusal.pin->hands), ft::VariantText(refusal.pin->thing.variant),
                           why, actor->IsInCombat() ? "in combat" : "out of combat");
        }
    }
    return true;
}

void EquipObjectHook(RE::ActorEquipManager *self, RE::Actor *actor, RE::TESBoundObject *object,
                     RE::ExtraDataList *extra, std::uint32_t count, const RE::BGSEquipSlot *slot, bool queue,
                     bool force, bool sounds, bool applyNow)
{
    if (g_ownEquipDepth == 0 && actor && object && Refused(actor, object, extra, slot))
        return;
    g_equipObject(self, actor, object, extra, count, slot, queue, force, sounds, applyNow);
}

void EquipSpellHook(RE::ActorEquipManager *self, RE::Actor *actor, RE::SpellItem *spell, const RE::BGSEquipSlot *slot)
{
    RE::ExtraDataList *none = nullptr;
    if (g_ownEquipDepth == 0 && actor && spell && Refused(actor, spell, none, slot))
        return;
    g_equipSpell(self, actor, spell, slot);
}

void EquipShoutHook(RE::ActorEquipManager *self, RE::Actor *actor, RE::TESShout *shout)
{
    RE::ExtraDataList *none = nullptr;
    if (g_ownEquipDepth == 0 && actor && shout && Refused(actor, shout, none, nullptr))
        return;
    g_equipShout(self, actor, shout);
}

// One detour, by address-library id: the same pair the library's own
// wrapper resolves. Says so at error level when it cannot be placed.
template <typename Fn> bool Detour(const char *what, REL::RelocationID id, Fn &original, Fn hook)
{
    const REL::Relocation<std::uintptr_t> target{id};
    original = reinterpret_cast<Fn>(target.address());
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&reinterpret_cast<PVOID &>(original), reinterpret_cast<PVOID>(hook));
    const LONG result = DetourTransactionCommit();
    if (result != NO_ERROR)
    {
        log::pins.error("could not detour {} (Detours error {}) -- the engine's equips of that kind will not be "
                        "refused against the pins and bans",
                        what, result);
        return false;
    }
    log::pins.info("{} at {:X} detoured -- refused against the pins and bans", what, target.address());
    return true;
}

} // namespace

void RefuseEquipsAgainstPins()
{
    // The engine's three equip entries: an item, a spell into a hand, a
    // shout or power into the voice.
    Detour("ActorEquipManager::EquipObject", addr::kEquipObject, g_equipObject, &EquipObjectHook);
    Detour("ActorEquipManager::EquipSpell", addr::kEquipSpell, g_equipSpell, &EquipSpellHook);
    Detour("ActorEquipManager::EquipShout", addr::kEquipShout, g_equipShout, &EquipShoutHook);
}

} // namespace ft::game
