#include "selection.h"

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
