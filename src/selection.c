#include "selection.h"
#include <wctype.h>

int findPrefix(const wchar_t *prefix, int start, int count, const wchar_t *(*nameAt)(int))
{
    if (!prefix || !*prefix || count <= 0) return -1;
    int row = start >= 0 && start < count ? start : 0;
    for (int left = count; left > 0; --left) {
        const wchar_t *name = nameAt(row);
        size_t i = 0;
        while (prefix[i] && name[i] && towlower(prefix[i]) == towlower(name[i])) ++i;
        if (!prefix[i]) return row;
        if (++row == count) row = 0;
    }
    return -1;
}

bool joinPath(wchar_t *out, const wchar_t *base, const wchar_t *name)
{
    size_t n = wcslen(base);
    bool slash = n && base[n-1] != L'\\';
    if (n + slash + wcslen(name) >= PATH_CAPACITY) return false;
    wcscpy(out, base);
    if (slash) wcscat(out, L"\\");
    wcscat(out, name);
    return true;
}

bool newItemPath(wchar_t *out, const wchar_t *base, bool folder, unsigned number)
{
    if (!*base || !number) return false;
    const wchar_t *label = folder ? L"新しいフォルダー" : L"新しいファイル";
    if (number == 1) return joinPath(out, base, label);
    wchar_t name[PATH_CAPACITY];
    int n = swprintf(name, PATH_CAPACITY, L"%ls (%u)", label, number);
    return n > 0 && n < PATH_CAPACITY && joinPath(out, base, name);
}

uint64_t selectedBytes(NextSelected next)
{
    uint64_t total = 0;
    SelectedItem item;
    int row = -1;
    while (next(&row, &item)) {
        if (!item.folder) total += item.size;
    }
    return total;
}

size_t selectedPaths(wchar_t *out, size_t capacity, const wchar_t *base,
                     int expected, NextSelected next)
{
    if (expected <= 0) return 0;
    int row = -1;
    SelectedItem item;
    size_t used = 0;
    for (int i = 0; i < expected; ++i) {
        wchar_t path[PATH_CAPACITY];
        if (!next(&row, &item) || !joinPath(path, base, item.name)) return 0;
        size_t length = wcslen(path) + 1;
        if (length >= capacity - used) return 0;
        wmemcpy(out + used, path, length);
        used += length;
    }
    if (next(&row, &item)) return 0;
    out[used] = L'\0';
    return used + 1;
}

bool validItemName(const wchar_t *name)
{
    size_t n = wcslen(name);
    if (!n || name[n-1] == L'.' || name[n-1] == L' ') return false;
    if (wcspbrk(name, L"<>:\"/\\|?*")) return false;
    for (size_t i = 0; i < n; ++i)
        if (name[i] < 32) return false;

    // DOS device names remain reserved even when followed by an extension.
    size_t stem = wcscspn(name, L".");
    while (stem && name[stem-1] == L' ') --stem;
    if (stem != 3 && stem != 4) return true;
    wchar_t prefix[4] = {0};
    for (size_t i = 0; i < 3; ++i) {
        wchar_t c = name[i];
        prefix[i] = c >= L'a' && c <= L'z' ? c - L'a' + L'A' : c;
    }
    if (stem == 3)
        return wcscmp(prefix, L"CON") && wcscmp(prefix, L"PRN") &&
               wcscmp(prefix, L"AUX") && wcscmp(prefix, L"NUL");
    return (wcscmp(prefix, L"COM") && wcscmp(prefix, L"LPT")) ||
           !wcschr(L"123456789¹²³", name[3]);
}

void openRows(const int *rows, int n, bool separate,
              bool (*confirm)(int), void (*openItem)(int, bool))
{
    if (n >= 10 && !confirm(n)) return;
    // Keep the original list intact when a batch includes folders.
    for (int i = 0; i < n; ++i)
        openItem(rows[i], separate || n > 1);
}
