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

int main(void)
{
    testSizes();
    testJoin();
    testPaths();
    puts("PASS: selectedBytes, joinPath, selectedPaths");
    return 0;
}
