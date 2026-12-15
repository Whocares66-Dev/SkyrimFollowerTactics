// Names from the game into UTF-8 (issue #27). Bytes are escaped, so the
// file's own encoding cannot change what is compared.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include "core/GameText.h"
#include "core/LogEvent.h"
#include "core/Profile.h"

#include <string>

using namespace ft;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("UTF-8 and ASCII names are kept as they are", "[gametext]")
{
    CHECK(GameText("Lydia") == "Lydia");
    CHECK(GameText("R\xC3\xA1n") == "R\xC3\xA1n");
    // "Sword" in Russian, and a four-byte character.
    CHECK(GameText("\xD0\x9C\xD0\xB5\xD1\x87") == "\xD0\x9C\xD0\xB5\xD1\x87");
    CHECK(GameText("\xF0\x9F\x97\xA1") == "\xF0\x9F\x97\xA1");
    CHECK(GameText("").empty());
    CHECK(GameText(nullptr).empty());
}

TEST_CASE("a Windows-1252 name is decoded", "[gametext]")
{
    // Maelstrom's Rán; a name that gives the message reported on issue #27.
    CHECK(GameText("R\xE1n") == "R\xC3\xA1n");
    CHECK(GameText("Bl\xE1kn") == "Bl\xC3\xA1kn");
    CHECK(GameText("J\xF6tunn") == "J\xC3\xB6tunn");
    // 0x80-0x9F are not Latin-1: the euro sign, a curly quote.
    CHECK(GameText("\x80") == "\xE2\x82\xAC");
    CHECK(GameText("\x92") == "\xE2\x80\x99");
    // An unassigned byte is kept, as the C1 control of its number.
    CHECK(GameText("\x81") == "\xC2\x81");
    // Not UTF-8 as a whole: a stray lead byte, an overlong form, a surrogate.
    CHECK(GameText("\xC3") == "\xC3\x83");
    CHECK(GameText("\xC0\xAF") == "\xC3\x80\xC2\xAF");
    CHECK(GameText("\xED\xA0\x80") == "\xC3\xAD\xC2\xA0\xE2\x82\xAC");
}

TEST_CASE("every name comes out as UTF-8 the event log writes, and stays so", "[gametext]")
{
    // The throw in issue #27, and the same name taken in.
    const log::Field raw("itemName", "Bl\xE1kn");
    REQUIRE_THROWS_WITH(log::FormatEvent(log::Level::Info, "equip.applied", "0", "0", {&raw, 1}),
                        ContainsSubstring("type_error.316") && ContainsSubstring("index 3: 0x6B"));
    const log::Field taken("itemName", GameText("Bl\xE1kn"));
    REQUIRE_NOTHROW(log::FormatEvent(log::Level::Info, "equip.applied", "0", "0", {&taken, 1}));

    // Every name x, a, b, k for a in 1-255 and b in 0-255 (b = 0 ends it after a).
    for (int a = 1; a < 256; ++a)
    {
        for (int b = 0; b < 256; ++b)
        {
            const char bytes[] = {'x', static_cast<char>(a), static_cast<char>(b), 'k', '\0'};
            const std::string name = GameText(bytes);
            REQUIRE_NOTHROW(nlohmann::json(name).dump());
            // Taken in twice is taken in once: a name read back from the
            // save matches the one read from the game.
            REQUIRE(GameText(name.c_str()) == name);
        }
    }
}

TEST_CASE("a follower's name taken in goes into the co-save and back unchanged", "[gametext]")
{
    Profile profile;
    profile.followerName = "R\xE1n";
    REQUIRE_THROWS_WITH(WriteProfile(profile, FormCodec::Hex()), ContainsSubstring("type_error.316"));

    profile.followerName = GameText("R\xE1n");
    const auto read = ReadProfile(WriteProfile(profile, FormCodec::Hex()), FormCodec::Hex());
    REQUIRE(read.profile.has_value());
    CHECK(read.profile->followerName == GameText("R\xE1n"));
}
