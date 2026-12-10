#pragma once
#include <array>
#include <string_view>

// Version numbers like "1.2.3", as written in release tags ("v1.2.3").
// Kept free of Windows so tests/ can check them.

// Up to four numbers; missing ones count as 0, so "1.2" is 1.2.0.0.
using Version = std::array<unsigned, 4>;

// Reads "1.2.3", "v1.2.3" or "V1.2". Anything else, such as "1.2.3-beta",
// "1..2" or "latest", is refused (returns false) rather than guessed at.
bool ParseVersion(std::wstring_view text, Version& version);

// True only when both parse and `candidate` is the later version. Each part
// is compared as a number, so 1.10 is newer than 1.9.
bool IsNewerVersion(std::wstring_view candidate, std::wstring_view current);
