// Tests for reading and comparing version numbers from release tags.
#include "version_compare.h"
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

bool Parses(const wchar_t* text, Version expected) {
    Version version;
    return ParseVersion(text, version) && version == expected;
}

bool Refuses(const wchar_t* text) {
    Version version;
    return !ParseVersion(text, version);
}

void TestParse() {
    CHECK(Parses(L"1.2.3", {1, 2, 3, 0}));
    CHECK(Parses(L"v1.2.3", {1, 2, 3, 0}));
    CHECK(Parses(L"V1.2.3", {1, 2, 3, 0}));
    CHECK(Parses(L"1", {1, 0, 0, 0}));
    CHECK(Parses(L"1.2", {1, 2, 0, 0}));
    CHECK(Parses(L"1.2.3.4", {1, 2, 3, 4}));
    CHECK(Parses(L" v1.0.0\n", {1, 0, 0, 0})); // stray spaces around a tag
    CHECK(Parses(L"1.010", {1, 10, 0, 0}));
    CHECK(Parses(L"999999999", {999999999, 0, 0, 0}));

    CHECK(Refuses(L""));
    CHECK(Refuses(L"v"));
    CHECK(Refuses(L"latest"));
    CHECK(Refuses(L"1.2.3-beta"));
    CHECK(Refuses(L"1..2"));
    CHECK(Refuses(L".1"));
    CHECK(Refuses(L"1."));
    CHECK(Refuses(L"1.2.3.4.5"));
    CHECK(Refuses(L"vv1"));
    CHECK(Refuses(L"1 .2"));
    CHECK(Refuses(L"-1"));
    CHECK(Refuses(L"1234567890")); // would overflow
}

void TestNewer() {
    CHECK(IsNewerVersion(L"v1.0.1", L"1.0.0"));
    CHECK(IsNewerVersion(L"v1.1.0", L"1.0.9"));
    CHECK(IsNewerVersion(L"v2.0.0", L"1.99.99"));
    // Compared as numbers, not text: as text, "1.9" sorts after "1.10".
    CHECK(IsNewerVersion(L"v1.10.0", L"1.9.0"));
    CHECK(!IsNewerVersion(L"v1.9.0", L"1.10.0"));

    CHECK(!IsNewerVersion(L"v1.0.0", L"1.0.0")); // same version
    CHECK(!IsNewerVersion(L"v1.0", L"1.0.0"));   // same, written shorter
    CHECK(!IsNewerVersion(L"v0.9.0", L"1.0.0")); // older

    // A tag that isn't a plain version never counts as an update.
    CHECK(!IsNewerVersion(L"v2.0.0-beta", L"1.0.0"));
    CHECK(!IsNewerVersion(L"nightly", L"1.0.0"));
    CHECK(!IsNewerVersion(L"v2.0.0", L"broken"));
}

} // namespace

int main() {
    TestParse();
    TestNewer();
    std::printf(failures ? "%d check(s) failed\n" : "All checks passed\n", failures);
    return failures ? 1 : 0;
}
