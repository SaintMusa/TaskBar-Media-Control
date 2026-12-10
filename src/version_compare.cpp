#include "version_compare.h"

namespace {

// Nine digits always fit in an unsigned; longer is not a real version.
constexpr size_t kMaxDigits = 9;

std::wstring_view Trimmed(std::wstring_view text) {
    const size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) return {};
    return text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1);
}

} // namespace

bool ParseVersion(std::wstring_view text, Version& version) {
    version = {};
    text = Trimmed(text);
    if (!text.empty() && (text.front() == L'v' || text.front() == L'V')) text.remove_prefix(1);
    if (text.empty()) return false;

    size_t part = 0;
    size_t digits = 0;
    for (const wchar_t c : text) {
        if (c == L'.') {
            if (digits == 0 || ++part == version.size()) return false; // "1..2", ".1", or a fifth part
            digits = 0;
        } else if (c >= L'0' && c <= L'9') {
            if (++digits > kMaxDigits) return false;
            version[part] = version[part] * 10 + static_cast<unsigned>(c - L'0');
        } else {
            return false;
        }
    }
    return digits > 0; // "1." ends without a number
}

bool IsNewerVersion(std::wstring_view candidate, std::wstring_view current) {
    Version a, b;
    if (!ParseVersion(candidate, a) || !ParseVersion(current, b)) return false;
    return a > b; // std::array compares part by part, left to right
}
