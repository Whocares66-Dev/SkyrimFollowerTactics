#pragma once
// A name from the game, in UTF-8. The official strings files are UTF-8, but a
// plugin that keeps its names inline, or a translation saved by an older tool,
// can hold them in Windows-1252: Maelstrom's "R\xE1n". The game shows both,
// reading a string as UTF-8 when it is valid UTF-8 and by the code page when
// it is not. Everything we keep, show and write is UTF-8 (the JSON writers
// throw on anything else, issue #27), so every name is taken in through here.
// No Skyrim.

#include <string>

namespace ft
{

// `text` as it is when it is valid UTF-8, and decoded from Windows-1252 when
// it is not; null is empty. Every byte decodes, the five 1252 leaves unassigned
// to the C1 control of the same number, so no two names that are not UTF-8
// come out the same, and a name already taken in comes out unchanged: one
// read from the game and one read back from the save still compare equal.
// The code page is fixed: a name saved in 1251 or 1250 comes out as the
// Latin letters of the same bytes.
[[nodiscard]] std::string GameText(const char *text);

} // namespace ft
