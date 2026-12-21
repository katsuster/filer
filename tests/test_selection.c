#include "selection.h"
#include <stdio.h>
#include <stdlib.h>

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static const SelectedItem items[] = {
    { L"資料", 999, true },
    { L"a b.txt", 10, false },
    { L"empty", 0, false },
    { L"動画.mp4", UINT64_C(5000000000), false }
};
static unsigned mask;

static bool nextSelected(int *row, SelectedItem *item)
{
    while (++*row < (int)LENGTH(items)) {
        if (mask & (1u << *row)) {
            *item = items[*row];
            return true;
        }
    }
    return false;
}

static void testSizes(void)
{
    for (mask = 0; mask < 16; ++mask) {
        uint64_t expected = (mask & 2 ? 10 : 0) + (mask & 8 ? UINT64_C(5000000000) : 0);
        CHECK(selectedBytes(nextSelected) == expected);
    }
}

static void testJoin(void)
{
    wchar_t path[PATH_CAPACITY], name[PATH_CAPACITY];
    CHECK(joinPath(path, L"C:\\", L"資料"));
    CHECK(wcscmp(path, L"C:\\資料") == 0);
    CHECK(joinPath(path, L"C:\\資料", L"a b.txt"));
    CHECK(wcscmp(path, L"C:\\資料\\a b.txt") == 0);
    wmemset(name, L'x', LENGTH(name));
    name[PATH_CAPACITY - 4] = 0;
    CHECK(joinPath(path, L"C:\\", name));
    CHECK(wcslen(path) == PATH_CAPACITY - 1);
    name[PATH_CAPACITY - 4] = L'x';
    name[PATH_CAPACITY - 3] = 0;
    CHECK(!joinPath(path, L"C:\\", name));
}

static void testPaths(void)
{
    /* One explicit NUL and the string terminator end the clipboard list. */
    const wchar_t expected[] = L"C:\\資料\0C:\\a b.txt\0C:\\動画.mp4\0";
    wchar_t out[LENGTH(expected) + 1];
    wmemset(out, L'!', LENGTH(out));
    mask = 11;
    CHECK(selectedPaths(out, LENGTH(expected), L"C:\\", 3, nextSelected) == LENGTH(expected));
    CHECK(wmemcmp(out, expected, LENGTH(expected)) == 0);
    CHECK(out[LENGTH(expected)] == L'!');
    CHECK(!selectedPaths(out, LENGTH(expected) - 1, L"C:\\", 3, nextSelected));
    CHECK(!selectedPaths(out, LENGTH(out), L"C:\\", 2, nextSelected));
    CHECK(!selectedPaths(out, LENGTH(out), L"C:\\", 4, nextSelected));
    mask = 0;
    CHECK(!selectedPaths(out, LENGTH(out), L"C:\\", 0, nextSelected));
    CHECK(!selectedPaths(out, LENGTH(out), L"C:\\", 1, nextSelected));
}

static void testNames(void)
{
    const wchar_t *valid[] = { L"報告書 2026.txt", L".gitignore", L"資料", L"archive.tar.gz",
                               L"CONtent", L"COM10.txt", L"a.b", L"file" };
    const wchar_t *invalid[] = { L"", L".", L"..", L"end.", L"end ", L"a/b", L"..\\b",
                                 L"x:y", L"file*", L"a?", L"<a>", L"a|b", L"\"a\"", L"a\tb",
                                 L"con", L"PRN.txt", L"aux", L"NUL .txt", L"CoM1", L"lpt9.csv",
                                 L"LPT².txt" };
    for (size_t i = 0; i < LENGTH(valid); ++i) CHECK(validItemName(valid[i]));
    for (size_t i = 0; i < LENGTH(invalid); ++i) CHECK(!validItemName(invalid[i]));
}

static int prompts, opened, expectedCount;
static bool accept, expectedSeparate;
static const int rows[] = { 0, 3, 4, 7, 11, 16, 21, 25, 31, 32, 35 };

static bool confirmOpen(int n)
{
    CHECK(opened == 0);
    CHECK(n == expectedCount);
    ++prompts;
    return accept;
}

static void recordOpen(int row, bool separate)
{
    CHECK(opened < expectedCount && rows[opened] == row);
    CHECK(separate == expectedSeparate);
    ++opened;
}

static void testOpen(void)
{
    for (int n = 0; n <= (int)LENGTH(rows); ++n) {
        for (int yes = 0; yes <= 1; ++yes) {
            prompts = opened = 0;
            expectedCount = n;
            expectedSeparate = n > 1;
            accept = yes;
            openRows(rows, n, false, confirmOpen, recordOpen);
            CHECK(prompts == (n >= 10 ? 1 : 0));
            CHECK(opened == (n >= 10 && !yes ? 0 : n));
        }
    }
    prompts = opened = 0;
    expectedCount = 1;
    expectedSeparate = true;
    openRows(rows, 1, true, confirmOpen, recordOpen);
    CHECK(opened == 1 && !prompts);
}

int main(void)
{
    testOpen();
    testNames();
    testSizes();
    testJoin();
    testPaths();
    puts("PASS: openRows, validItemName, selectedBytes, joinPath, selectedPaths");
    return 0;
}
