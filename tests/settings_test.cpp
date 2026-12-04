// Tests for the limits on values read from settings.ini.
#include "settings.h"
#include <cstdio>

namespace {

int failures = 0;

#define CHECK(condition)                                               \
    do {                                                               \
        if (!(condition)) {                                            \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
            ++failures;                                                \
        }                                                              \
    } while (0)

void TestHideAfterPausedSeconds() {
    CHECK(ClampHideAfterPausedSeconds(30) == 30);
    CHECK(ClampHideAfterPausedSeconds(1) == 1);
    CHECK(ClampHideAfterPausedSeconds(86400) == 86400);
    // 0 is what the profile API returns for text it can't read, like "abc";
    // as a timer it would hide the widget at once.
    CHECK(ClampHideAfterPausedSeconds(0) == 1);
    // "-1" in the file comes back as 4294967295.
    CHECK(ClampHideAfterPausedSeconds(4294967295u) == 86400);
    // The smallest value whose milliseconds overflow 32 bits (it used to hide after 0.7 s).
    CHECK(ClampHideAfterPausedSeconds(4294968) == 86400);
    // Whatever goes in, the timer's milliseconds fit in a UINT.
    CHECK(ClampHideAfterPausedSeconds(4294967295u) * 1000ull <= 0xFFFFFFFFull);
}

} // namespace

int main() {
    TestHideAfterPausedSeconds();
    std::printf(failures ? "%d check(s) failed\n" : "All checks passed\n", failures);
    return failures ? 1 : 0;
}
