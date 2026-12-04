#include "game/Roster.h"

#include "core/CoSave.h"
#include "core/Files.h"
#include "core/I18n.h"
#include "core/LogSettings.h"
#include "core/Roster.h"
#include "game/CombatStyles.h"
#include "game/Log.h"
#include "game/Profiles.h"
#include "game/Sensors.h"
#include "game/Util.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>

namespace ft::game
{
namespace
{

using ft::i18n::Tr;
using ft::i18n::TrFormat;

// The book (core/Roster.h) and the reference -> key cache: one lock,
// shared for the reads the AI's threads make on every rescore.
std::shared_mutex g_mutex;
ft::RosterBook g_book;
// The reference's key, with the base it was worked out from: a dynamic
// reference's FormID can be handed to another actor later in the session,
// and a cached key whose base no longer matches is worked out again.
struct Cached
{
    std::string key;
    RE::FormID base{0};
};
std::unordered_map<std::uint32_t, Cached> g_keyOf;

// From the ini, once.
std::atomic_bool g_manageAll{false};
std::atomic_bool g_confirm{false};
std::atomic<std::uint32_t> g_hotkey{0};

// Who a roster entry is. A unique NPC by their base record, as their
// tactics are (game/Profiles.h): one Lydia whatever their reference. One
// that is not unique -- hirelings, guards, a mod's generic companions --
// by the placed reference, so two of one base are two entries: the
// plugin's own id where it has one ("Skyrim.esm-1A2B3#ref"), the runtime
// id for one placed at runtime ("ref-FF001234"), which the save keeps.
// The placed reference's plugin key, "Skyrim.esm-A2C94#ref" -- the form
// the training ledger's keys take too -- or nothing for one placed at
// runtime.
std::optional<std::string> ReferenceKeyOf(RE::Actor *actor)
{
    if (const RE::TESFile *file = actor->IsDynamicForm() ? nullptr : actor->GetFile(0))
        return fmt::format("{}-{:X}#ref", file->GetFilename(), actor->GetLocalFormID());
    return std::nullopt;
}

// The key their tactics record is filed under (game/Profiles.h,
// IdentifyFollower), worked out the same way by core's rules but without
// its log line: this is asked every tick of a follower not yet adopted.
std::string ProfileKeyOf(RE::Actor *actor)
{
    auto stable = [](RE::TESForm *f) { return f && !f->IsDynamicForm() && f->GetFile(0); };
    RE::TESForm *base = actor->GetActorBase();
    const ft::KeyedBy by = ft::ChooseKeyRecord(stable(base), stable(actor));
    if (by == ft::KeyedBy::Dynamic)
        return ft::DynamicKey(actor->GetFormID());
    RE::TESForm *record = by == ft::KeyedBy::Base ? base : actor;
    return ft::FollowerKey(record->GetFile(0)->GetFilename(), record->GetLocalFormID());
}

std::string RosterKeyOf(RE::Actor *actor)
{
    const auto *npc = actor->GetActorBase();
    if (!npc || npc->IsUnique())
        return ProfileKeyOf(actor);
    if (auto key = ReferenceKeyOf(actor))
        return *key;
    return fmt::format("ref-{:08X}", actor->GetFormID());
}

// Every key the old build may have kept this follower under: the roster's
// own, their tactics record's, their reference's. Game thread.
std::vector<std::string> LegacyCandidates(RE::Actor *actor, const std::string &key)
{
    std::vector<std::string> out{key, ProfileKeyOf(actor)};
    if (auto ref = ReferenceKeyOf(actor))
        out.push_back(std::move(*ref));
    return out;
}

// The reference's key, cached while its base is the one it was worked out
// from. Game thread: it reads records. Worked out afresh, the book is told
// the other keys the old build may have kept them under (core/Roster.h,
// Learn), so the panel's Remove, which knows only the roster key, strikes
// them all.
std::string KeyOf(RE::Actor *actor)
{
    const std::uint32_t id = actor->GetFormID();
    const auto *npc = actor->GetActorBase();
    const RE::FormID base = npc ? npc->GetFormID() : 0;
    {
        std::shared_lock lock(g_mutex);
        if (const auto it = g_keyOf.find(id); it != g_keyOf.end() && it->second.base == base)
            return it->second.key;
    }
    std::string key = RosterKeyOf(actor);
    const auto aliases = LegacyCandidates(actor, key);
    std::unique_lock lock(g_mutex);
    g_keyOf[id] = Cached{key, base};
    g_book.Learn(key, aliases);
    return key;
}

void Notify(const std::string &text)
{
    RE::SendHUDMessage::ShowHUDMessage(text.c_str());
}

// --- the hotkey --------------------------------------------------------------

// What the crosshair is on, as SKSE says it: kept by reference id, resolved
// when the key goes down.
std::atomic<std::uint32_t> g_crosshair{0};

class CrosshairSink final : public RE::BSTEventSink<SKSE::CrosshairRefEvent>
{
  public:
    RE::BSEventNotifyControl ProcessEvent(const SKSE::CrosshairRefEvent *event,
                                          RE::BSTEventSource<SKSE::CrosshairRefEvent> *) override
    {
        const RE::TESObjectREFR *ref = event ? event->crosshairRef.get() : nullptr;
        g_crosshair.store(ref ? ref->GetFormID() : 0, std::memory_order_relaxed);
        return RE::BSEventNotifyControl::kContinue;
    }
};

// The one waiting on the confirmation box.
std::atomic<std::uint32_t> g_pending{0};

void Toggle(RE::Actor *actor)
{
    const std::string name = DisplayNameOf(actor);
    if (IsOnRoster(actor))
    {
        RemoveFromRoster(actor);
        Notify(TrFormat("{} is no longer managed by Follower Tactics", name));
        return;
    }
    AddToRoster(actor);
    if (actor->IsPlayerTeammate() && !IsDismissedFollower(actor))
        Notify(TrFormat("{} is managed by Follower Tactics", name));
    else
        Notify(TrFormat("{} will be managed by Follower Tactics while following you", name));
}

void OnConfirm(std::uint8_t button)
{
    const std::uint32_t id = g_pending.exchange(0);
    if (button != 0 || id == 0)
        return;
    if (auto *actor = RE::TESForm::LookupByID<RE::Actor>(id); actor && !actor->IsDead())
        Toggle(actor);
}

void OnHotkey()
{
    auto *ui = RE::UI::GetSingleton();
    // Only in play: not in a menu, the console or a dialogue.
    if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) ||
        ui->IsMenuOpen(RE::Console::MENU_NAME))
        return;
    if (g_manageAll.load(std::memory_order_relaxed))
    {
        Notify(Tr("Follower Tactics manages everyone (manageAll in FollowerTactics.ini)"));
        return;
    }
    auto *actor = RE::TESForm::LookupByID<RE::Actor>(g_crosshair.load(std::memory_order_relaxed));
    if (!actor || actor->IsPlayerRef() || actor->IsDead())
        return;
    if (!IsPerson(actor))
    {
        Notify(TrFormat("{} cannot be managed: not a person", DisplayNameOf(actor)));
        return;
    }
    if (!g_confirm.load(std::memory_order_relaxed))
    {
        Toggle(actor);
        return;
    }
    const std::string name = DisplayNameOf(actor);
    const std::string question = IsOnRoster(actor)
                                     ? TrFormat("Stop managing {} with Follower Tactics?", name)
                                     : TrFormat("Are you sure you want to add {} to Follower Tactics?", name);
    g_pending.store(actor->GetFormID());
    RE::MessageBoxMenu::Create(question.c_str(), OnConfirm, 0, 25, 4, Tr("Yes"), Tr("No"));
}

class InputSink final : public RE::BSTEventSink<RE::InputEvent *>
{
  public:
    RE::BSEventNotifyControl ProcessEvent(RE::InputEvent *const *events,
                                          RE::BSTEventSource<RE::InputEvent *> *) override
    {
        for (const RE::InputEvent *event = events ? *events : nullptr; event; event = event->next)
        {
            const RE::ButtonEvent *button = event->AsButtonEvent();
            if (button && button->GetDevice() == RE::INPUT_DEVICE::kKeyboard && button->IsDown() &&
                button->GetIDCode() == g_hotkey.load(std::memory_order_relaxed))
                OnHotkey();
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

// Off the book under `key`, and the old save's other keys for them struck
// off too; their combat style back at once. Any thread.
bool RemoveKeys(const std::string &key, const std::vector<std::string> &alsoKnownAs)
{
    std::unique_lock lock(g_mutex);
    const std::string *name = g_book.NameOf(key);
    const std::string said = name ? *name : std::string();
    if (!g_book.Remove(key, alsoKnownAs))
        return false;
    log::profiles.info("roster: {} removed ({})", said, key);

    // Their record's combat style back now, not at the next load: on the
    // game thread, for each reference seen under the key.
    std::vector<std::uint32_t> refs;
    for (const auto &[id, cached] : g_keyOf)
        if (cached.key == key)
            refs.push_back(id);
    if (auto *tasks = SKSE::GetTaskInterface(); tasks && !refs.empty())
        tasks->AddTask([refs] {
            for (const std::uint32_t id : refs)
                if (auto *actor = RE::TESForm::LookupByID<RE::Actor>(id))
                    ReleaseCombatStyle(actor);
        });
    return true;
}

} // namespace

bool IsOnRoster(RE::Actor *actor)
{
    if (!actor)
        return false;
    if (g_manageAll.load(std::memory_order_relaxed))
        return true;
    const std::string key = KeyOf(actor);
    {
        std::shared_lock lock(g_mutex);
        if (g_book.Contains(key))
            return true;
        if (!g_book.Adopting())
            return false;
    }
    // From a save made before the roster: a follower now, the old build's
    // to manage, is adopted. The game's reads first, outside the lock.
    if (!actor->IsPlayerTeammate() || IsDismissedFollower(actor) || !IsPerson(actor))
        return false;
    const auto candidates = LegacyCandidates(actor, key);
    const std::string name = DisplayNameOf(actor);

    // Then decided again under the one lock (core/Roster.h, Consider): the
    // panel's thread may have taken them off, or a save ended legacy mode,
    // meanwhile.
    std::unique_lock lock(g_mutex);
    if (g_book.Contains(key))
        return true;
    const auto adoption = g_book.Consider(key, name, candidates);
    if (adoption == ft::RosterBook::Adoption::No)
        return false;
    log::profiles.info("roster: {} adopted from a save made before the roster{}", Describe(actor),
                       adoption == ft::RosterBook::Adoption::Pending ? " (kept from that save)" : "");
    return true;
}

bool IsOnRosterCached(std::uint32_t referenceId)
{
    if (g_manageAll.load(std::memory_order_relaxed))
        return true;
    std::shared_lock lock(g_mutex);
    const auto it = g_keyOf.find(referenceId);
    return it != g_keyOf.end() && g_book.Contains(it->second.key);
}

bool AddToRoster(RE::Actor *actor)
{
    if (!actor)
        return false;
    const std::string key = KeyOf(actor);
    const std::string name = DisplayNameOf(actor);
    // Every key the old save may list them under, struck off its pending
    // list: on the book, they are not waited for under another name.
    const auto aliases = LegacyCandidates(actor, key);
    std::unique_lock lock(g_mutex);
    const bool added = g_book.Add(key, name, aliases);
    if (added)
        log::profiles.info("roster: {} added ({})", name, key);
    return added;
}

bool RemoveFromRoster(RE::Actor *actor)
{
    if (!actor)
        return false;
    const std::string key = KeyOf(actor);
    // Every key the old save may still list them under, so they are not
    // adopted back from it.
    return RemoveKeys(key, LegacyCandidates(actor, key));
}

bool RemoveFromRosterByKey(const std::string &key)
{
    return RemoveKeys(key, {});
}

std::vector<RosterEntry> RosterEntries()
{
    std::shared_lock lock(g_mutex);
    return g_book.Entries();
}

std::uint32_t RosterReferenceOf(const std::string &key)
{
    std::shared_lock lock(g_mutex);
    for (const auto &[id, cached] : g_keyOf)
        if (cached.key == key)
            return id;
    return 0;
}

std::string RosterHotkeyName()
{
    const std::uint32_t key = g_hotkey.load(std::memory_order_relaxed);
    if (g_manageAll.load(std::memory_order_relaxed) || key == 0)
        return {};
    // The letter rows of a DirectInput keyboard, by scan code.
    constexpr std::string_view rows[] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    constexpr std::uint32_t starts[] = {0x10, 0x1E, 0x2C};
    for (std::size_t r = 0; r < 3; ++r)
        if (key >= starts[r] && key < starts[r] + rows[r].size())
            return std::string(1, rows[r][key - starts[r]]);
    return fmt::format("0x{:X}", key);
}

bool RosterLegacy()
{
    std::shared_lock lock(g_mutex);
    return g_book.Legacy();
}

bool RosterBypassed()
{
    return g_manageAll.load(std::memory_order_relaxed);
}

// The records' formats are core's (core/Roster.h).
std::string PackRoster()
{
    std::shared_lock lock(g_mutex);
    return g_book.Pack();
}

std::string PackRosterPending()
{
    std::shared_lock lock(g_mutex);
    return g_book.PackPending();
}

void RosterSaved()
{
    // This save carries a roster: from here it is opt-in. What the old save
    // listed and has not been seen yet stays pending (ROSP); a teammate it
    // kept nothing for is no longer adopted.
    std::unique_lock lock(g_mutex);
    if (g_book.Saved())
        log::profiles.info("roster: saved -- legacy mode over, {} follower(s) from the old save still to be seen",
                           g_book.PendingCount());
}

void LoadRoster(const std::string *payload, const std::string *pendingPayload, bool usedBefore,
                const std::vector<std::string> &legacyKeys)
{
    // The player has a tactics record too, and is never a follower: their
    // key would wait for ever. Worked out before the lock: it reads records.
    std::string playerKey;
    if (auto *player = RE::PlayerCharacter::GetSingleton())
        playerKey = IdentifyFollower(player).key;

    std::unique_lock lock(g_mutex);
    g_keyOf.clear();
    const auto report = g_book.Load(payload, pendingPayload, usedBefore, legacyKeys, playerKey);
    if (report.cutShort)
        log::profiles.warn("roster: a record is cut short -- {} entries and {} pending read", report.entries,
                           report.pending);
    if (payload)
        log::profiles.info("roster: {} follower(s) managed, {} from an older save still to be seen", report.entries,
                           report.pending);
    else if (report.legacy)
        log::profiles.info("roster: none in this save -- legacy mode: followers with you are kept, and {} the old "
                           "build kept anything for are adopted when next seen",
                           report.pending);
    else
        log::profiles.info("roster: the mod has not run on this save -- nobody is managed");
}

void RevertRoster()
{
    std::unique_lock lock(g_mutex);
    g_book.Clear();
    g_keyOf.clear();
}

void ForgetRosterPending()
{
    std::unique_lock lock(g_mutex);
    if (const std::size_t dropped = g_book.ForgetPending(); dropped > 0)
        log::profiles.info("roster: {} follower(s) from an older save no longer waited for", dropped);
}

std::size_t RosterPendingCount()
{
    std::shared_lock lock(g_mutex);
    return g_book.PendingCount();
}

void InstallRoster()
{
    std::vector<std::string> notes;
    const auto ini = ft::log::ParseIniSettings(ft::ReadText("Data/SKSE/Plugins/FollowerTactics.ini"), notes);
    for (const auto &note : notes)
        log::profiles.warn("FollowerTactics.ini: {}", note);
    g_manageAll.store(ini.rosterManageAll);
    g_confirm.store(ini.rosterConfirm);
    g_hotkey.store(ini.rosterHotkey);

    if (ini.rosterManageAll)
    {
        log::profiles.info("roster: off (manageAll) -- every follower is managed");
        return;
    }
    if (ini.rosterHotkey == 0)
    {
        log::profiles.info("roster: no hotkey -- followers are taken off from the panel only");
        return;
    }
    static CrosshairSink crosshair;
    static InputSink input;
    if (auto *source = SKSE::GetCrosshairRefEventSource())
        source->AddEventSink(&crosshair);
    if (auto *devices = RE::BSInputDeviceManager::GetSingleton())
        devices->AddEventSink(&input);
    log::profiles.info("roster: hotkey 0x{:X}{}", ini.rosterHotkey,
                       ini.rosterConfirm ? ", with a confirmation box" : "");
}

} // namespace ft::game
