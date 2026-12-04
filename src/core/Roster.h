#pragma once
// The roster's book: who Follower Tactics manages, and what a save made
// before the roster still has to hand over. Decided here, over plain
// strings; the game side (game/Roster.cpp) works out an actor's keys,
// holds the lock and asks. No Skyrim.
//
// Opt-in: nobody is on the book until added. A save the old build ran on
// has no roster record, and loads in LEGACY mode:
//   - every follower seen with the player is adopted -- the old build
//     managed them all -- until the first save that writes the roster;
//   - and the keys of everyone the old build kept anything for, near or
//     away -- tactics records, the training ledger's references -- are
//     PENDING: each adopted when next seen as a follower, across any
//     number of saves (the ROSP record), until seen or forgotten.
// Taking someone off is final either way: neither legacy mode nor a
// pending key brings them back.
//
// The co-save: ROST is key and name, length-prefixed, pair after pair;
// ROSP is keys, length-prefixed (core/CoSave.h, PutString).

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ft
{

struct RosterEntry
{
    std::string key;
    std::string name;
};

class RosterBook
{
  public:
    // On the book: managed.
    [[nodiscard]] bool Contains(const std::string &key) const;

    // Whether anything could still be adopted: legacy mode, or keys pending.
    // While neither, a follower not on the book is simply not managed.
    [[nodiscard]] bool Adopting() const noexcept
    {
        return legacy_ || !pending_.empty();
    }

    // A follower seen with the player, not on the book: adopt them if the
    // old save would have them. `key` is their roster key; `candidates`
    // every key the old build may have kept them under (their roster key
    // among them). On adopting, every candidate is struck off the pending
    // list.
    enum class Adoption
    {
        No,      // not the old build's, or taken off
        Legacy,  // a follower with the player, in legacy mode
        Pending, // one of the pending keys
    };
    Adoption Consider(const std::string &key, const std::string &name, const std::vector<std::string> &candidates);

    // The player's hotkey or button. Add: true if new. Remove: true if
    // they were on the book; either way they are not adopted back. Both
    // strike off the pending list the keys given and every key the book
    // has been told they go by (Learn): one on the book is not waited for
    // under another name, so a Remove that knows only the roster key -- the
    // panel's -- cannot leave a key behind that adopts them back.
    bool Add(const std::string &key, const std::string &name, const std::vector<std::string> &alsoKnownAs = {});
    bool Remove(const std::string &key, const std::vector<std::string> &alsoKnownAs = {});

    // The other keys the old build may have kept `key` under, as the game
    // works them out when it first meets them this session. Held for the
    // session, never saved; struck off the pending list at once while they
    // are on the book.
    void Learn(const std::string &key, const std::vector<std::string> &alsoKnownAs);

    // The roster record written: legacy mode is over (true if it was on).
    // Pending keys stay. Call only once ROST is written -- a failed write
    // leaves legacy mode on, and the save loads in it again.
    bool Saved();

    // The panel's "Stop waiting for them": how many keys were dropped.
    std::size_t ForgetPending();

    // A load. `roster` and `pending`: the ROST and ROSP payloads, null for
    // absent. `usedBefore`: the save holds records of the old build.
    // `legacyKeys`: what the old build kept, for a save with no ROST;
    // `playerKey` is never pending, whatever the save lists.
    struct LoadReport
    {
        std::size_t entries{0};
        std::size_t pending{0};
        bool legacy{false};
        bool cutShort{false}; // a payload ended mid-entry: what came before stands
    };
    LoadReport Load(const std::string *roster, const std::string *pending, bool usedBefore,
                    const std::vector<std::string> &legacyKeys, const std::string &playerKey);
    void Clear();

    [[nodiscard]] std::string Pack() const;
    [[nodiscard]] std::string PackPending() const;

    // Name order.
    [[nodiscard]] std::vector<RosterEntry> Entries() const;
    [[nodiscard]] const std::string *NameOf(const std::string &key) const;
    [[nodiscard]] bool Legacy() const noexcept
    {
        return legacy_;
    }
    [[nodiscard]] std::size_t PendingCount() const noexcept
    {
        return pending_.size();
    }

  private:
    std::map<std::string, std::string> entries_; // key -> name
    std::set<std::string> pending_;
    std::set<std::string> declined_;                       // taken off in legacy mode
    std::map<std::string, std::set<std::string>> aliases_; // key -> the other keys Learn was told

    // Every alias of `key` known, plus `also`, struck off the pending list.
    void StrikeAliases(const std::string &key, const std::vector<std::string> &also);
    bool legacy_{false};
};

} // namespace ft
