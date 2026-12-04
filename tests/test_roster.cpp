// The roster's book (core/Roster.h): who is managed, and what a save made
// before the roster hands over -- near or away, across saves.

#include <catch2/catch_test_macros.hpp>

#include "core/CoSave.h"
#include "core/Roster.h"

#include <string>
#include <vector>

using namespace ft;
using Adoption = RosterBook::Adoption;

namespace
{
// Lydia is unique: their roster key is their tactics key, their base record.
// The training ledger files them by their placed reference.
const std::string kLydia = "Skyrim.esm-A2C8E";
const std::string kLydiaRef = "Skyrim.esm-A2C94#ref";
const std::vector<std::string> kLydiaKeys{kLydia, kLydia, kLydiaRef};
const std::string kJenassa = "Skyrim.esm-B9982";
const std::string kJenassaRef = "Skyrim.esm-E1BA9#ref";
const std::vector<std::string> kJenassaKeys{kJenassa, kJenassa, kJenassaRef};
const std::string kPlayer = "Skyrim.esm-7";

// A save the old build ran on: no ROST, records of its own.
RosterBook LegacyLoad(const std::vector<std::string> &kept)
{
    RosterBook book;
    const auto report = book.Load(nullptr, nullptr, true, kept, kPlayer);
    REQUIRE(report.legacy);
    return book;
}

// Save and load the book through its records, as a co-save round trip.
RosterBook RoundTrip(RosterBook &book)
{
    const std::string roster = book.Pack();
    const std::string pending = book.PackPending();
    book.Saved();
    RosterBook loaded;
    loaded.Load(&roster, pending.empty() ? nullptr : &pending, true, {}, kPlayer);
    return loaded;
}
} // namespace

TEST_CASE("a save the mod never ran on starts with nobody managed and adopts nobody", "[roster]")
{
    RosterBook book;
    const auto report = book.Load(nullptr, nullptr, false, {}, kPlayer);
    REQUIRE_FALSE(report.legacy);
    REQUIRE(report.entries == 0);
    REQUIRE_FALSE(book.Adopting());
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
    REQUIRE_FALSE(book.Contains(kLydia));
}

TEST_CASE("opt-in: add and remove by hand", "[roster]")
{
    RosterBook book;
    REQUIRE(book.Add(kLydia, "Lydia"));
    REQUIRE_FALSE(book.Add(kLydia, "Lydia")); // already on it
    REQUIRE(book.Contains(kLydia));
    REQUIRE(book.Remove(kLydia));
    REQUIRE_FALSE(book.Remove(kLydia));
    REQUIRE_FALSE(book.Contains(kLydia));
}

TEST_CASE("legacy: a follower with the player is adopted, one not with them waits", "[roster]")
{
    // The old build kept Lydia's tactics and training, and Jenassa's tactics.
    RosterBook book = LegacyLoad({kLydia, kLydiaRef, kJenassa});
    REQUIRE(book.PendingCount() == 3);

    // Lydia is seen: adopted from the list, and both their keys struck off.
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    REQUIRE(book.Contains(kLydia));
    REQUIRE(book.PendingCount() == 1);

    // A teammate the old build kept nothing for: still adopted in legacy mode.
    REQUIRE(book.Consider("Skyrim.esm-1348A", "Uthgerd", {"Skyrim.esm-1348A"}) == Adoption::Legacy);
}

TEST_CASE("legacy: the player is never pending, whatever the save lists", "[roster]")
{
    RosterBook book = LegacyLoad({kPlayer, kJenassa});
    REQUIRE(book.PendingCount() == 1);

    // The same from a ROSP record.
    std::string pending;
    PutString(pending, kPlayer);
    PutString(pending, kJenassa);
    const std::string roster;
    RosterBook loaded;
    loaded.Load(&roster, &pending, true, {}, kPlayer);
    REQUIRE(loaded.PendingCount() == 1);
}

TEST_CASE("a follower away at the first save is still adopted saves later", "[roster]")
{
    // Jenassa waits in Whiterun; the player is in Riften.
    RosterBook book = LegacyLoad({kJenassa, kJenassaRef});

    // Saved before they are seen: legacy mode ends, their keys stay pending.
    RosterBook second = RoundTrip(book);
    REQUIRE_FALSE(second.Legacy());
    REQUIRE(second.PendingCount() == 2);

    // And once more.
    RosterBook third = RoundTrip(second);
    REQUIRE(third.PendingCount() == 2);

    // A teammate the old build kept nothing for is no longer adopted.
    REQUIRE(third.Consider("Skyrim.esm-1348A", "Uthgerd", {"Skyrim.esm-1348A"}) == Adoption::No);

    // Jenassa found: adopted, nothing left waiting.
    REQUIRE(third.Consider(kJenassa, "Jenassa", kJenassaKeys) == Adoption::Pending);
    REQUIRE(third.Contains(kJenassa));
    REQUIRE(third.PendingCount() == 0);
    REQUIRE_FALSE(third.Adopting());
}

TEST_CASE("pending by the training ledger's key alone still adopts", "[roster]")
{
    // Trained but given no tactics: only the reference key was kept.
    RosterBook book = LegacyLoad({kLydiaRef});
    book.Saved();
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    REQUIRE(book.Contains(kLydia));
}

TEST_CASE("taken off in legacy mode, a follower is not adopted back", "[roster]")
{
    RosterBook book = LegacyLoad({kLydia, kLydiaRef});
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    REQUIRE(book.Remove(kLydia, kLydiaKeys));
    // Still a teammate, still legacy mode: the next tick asks again.
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
    REQUIRE_FALSE(book.Contains(kLydia));
    // And after the save.
    RosterBook loaded = RoundTrip(book);
    REQUIRE(loaded.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
}

TEST_CASE("removing a pending follower before they are seen strikes every key", "[roster]")
{
    // The hotkey on Lydia while they are still pending: the game side asks
    // Consider first (they are adopted), then Remove with all their keys.
    RosterBook book = LegacyLoad({kLydia, kLydiaRef});
    book.Saved();
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    REQUIRE(book.Remove(kLydia, kLydiaKeys));
    REQUIRE(book.PendingCount() == 0);
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);

    // Removed by the panel's key alone, the reference key goes too, since
    // adoption struck it already.
    RosterBook other = LegacyLoad({kJenassa, kJenassaRef});
    other.Saved();
    REQUIRE(other.Consider(kJenassa, "Jenassa", kJenassaKeys) == Adoption::Pending);
    REQUIRE(other.Remove(kJenassa));
    REQUIRE(other.Consider(kJenassa, "Jenassa", kJenassaKeys) == Adoption::No);
}

TEST_CASE("added back by hand after being taken off", "[roster]")
{
    RosterBook book = LegacyLoad({kLydia});
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    REQUIRE(book.Remove(kLydia, kLydiaKeys));
    REQUIRE(book.Add(kLydia, "Lydia"));
    REQUIRE(book.Contains(kLydia));
    // Off and on again still in legacy mode: off holds.
    REQUIRE(book.Remove(kLydia));
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
}

TEST_CASE("added by hand while away, then taken off from the panel, stays off", "[roster]")
{
    // The old save kept Lydia under their tactics key and the ledger's.
    // Lydia waits in another hold; the key adds them before the tick has
    // seen them follow, so the ledger's key is still pending.
    RosterBook book = LegacyLoad({kLydia, kLydiaRef});
    REQUIRE(book.Add(kLydia, "Lydia", kLydiaKeys));
    // Every key the old save had them under is struck: nothing left to wait for.
    REQUIRE(book.PendingCount() == 0);
    book.Saved();

    // The panel's Remove knows only the roster key.
    REQUIRE(book.Remove(kLydia));
    // They follow again: not adopted back from the old save.
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
    REQUIRE_FALSE(book.Contains(kLydia));
}

TEST_CASE("taken off from the panel, the keys the book was told are struck too", "[roster]")
{
    // A roster from a save, with a key of theirs still pending from an older
    // one: the book never saw them added, so it was not told the alias then.
    const std::string roster = [] {
        RosterBook b;
        b.Add(kLydia, "Lydia");
        return b.Pack();
    }();
    const std::string pending = [] {
        RosterBook b = LegacyLoad({kLydiaRef});
        return b.PackPending();
    }();
    RosterBook book;
    book.Load(&roster, &pending, true, {}, kPlayer);
    REQUIRE(book.Contains(kLydia));
    REQUIRE(book.PendingCount() == 1);

    // The game side learns the aliases when it first works out their key.
    book.Learn(kLydia, kLydiaKeys);
    REQUIRE(book.Remove(kLydia));
    REQUIRE(book.PendingCount() == 0);
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::No);
}

TEST_CASE("legacy mode lasts until the roster is written", "[roster]")
{
    RosterBook book = LegacyLoad({});
    REQUIRE(book.Legacy());
    // A failed write never calls Saved: still legacy, still adopting.
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Legacy);
    REQUIRE(book.Saved());
    REQUIRE_FALSE(book.Saved()); // once
    REQUIRE(book.Consider(kJenassa, "Jenassa", kJenassaKeys) == Adoption::No);
}

TEST_CASE("stop waiting forgets the pending keys only", "[roster]")
{
    RosterBook book = LegacyLoad({kLydia, kJenassa});
    REQUIRE(book.Consider(kLydia, "Lydia", kLydiaKeys) == Adoption::Pending);
    book.Saved();
    REQUIRE(book.ForgetPending() == 1);
    REQUIRE(book.Contains(kLydia));
    REQUIRE(book.Consider(kJenassa, "Jenassa", kJenassaKeys) == Adoption::No);
}

TEST_CASE("the records round-trip, and a cut-short record keeps what came before", "[roster]")
{
    RosterBook book;
    book.Add(kLydia, "Lydia");
    book.Add(kJenassa, "Jenassa");
    RosterBook loaded = RoundTrip(book);
    REQUIRE(loaded.Contains(kLydia));
    REQUIRE(loaded.Contains(kJenassa));
    const auto entries = loaded.Entries();
    REQUIRE(entries.size() == 2);
    REQUIRE(entries[0].name == "Jenassa"); // name order
    REQUIRE(entries[1].name == "Lydia");

    // Cut in the middle of the second entry's name.
    std::string roster = book.Pack();
    roster.resize(roster.size() - 2);
    RosterBook cut;
    const auto report = cut.Load(&roster, nullptr, true, {}, kPlayer);
    REQUIRE(report.cutShort);
    REQUIRE(report.entries == 1);

    // Garbage reads as a cut-short record, not a crash.
    const std::string garbage(4, static_cast<char>(0xFF));
    RosterBook junk;
    REQUIRE(junk.Load(&garbage, &garbage, true, {}, kPlayer).cutShort);
}

TEST_CASE("an empty roster record is a save made with the roster: not legacy", "[roster]")
{
    const std::string empty;
    RosterBook book;
    const auto report = book.Load(&empty, nullptr, true, {kLydia}, kPlayer);
    REQUIRE_FALSE(report.legacy);
    REQUIRE(report.entries == 0);
    REQUIRE(report.pending == 0); // legacyKeys are for a save without ROST only
    REQUIRE_FALSE(book.Adopting());
}

TEST_CASE("one already on the book is not waited for", "[roster]")
{
    RosterBook book;
    book.Add(kLydia, "Lydia");
    std::string roster = book.Pack();
    std::string pending;
    PutString(pending, kLydia);
    RosterBook loaded;
    REQUIRE(loaded.Load(&roster, &pending, true, {}, kPlayer).pending == 0);
}

TEST_CASE("a load replaces everything the last session had", "[roster]")
{
    RosterBook book = LegacyLoad({kLydia});
    book.Add(kJenassa, "Jenassa");
    book.Load(nullptr, nullptr, false, {}, kPlayer);
    REQUIRE_FALSE(book.Contains(kJenassa));
    REQUIRE_FALSE(book.Legacy());
    REQUIRE(book.PendingCount() == 0);
}
