#define _WIN32_WINNT 0x0601
#include "directory.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdlib.h>
#include <limits.h>
#include "selection.h"

_Static_assert(MAX_PATH == PATH_CAPACITY, "Path buffer sizes must match");

static int compare(const void *a, const void *b)
{
    const Entry *x = a, *y = b;
    if (x->folder != y->folder) return y->folder - x->folder;
    return StrCmpLogicalW(x->name, y->name);
}

/* Commit a new listing only after enumeration succeeds. */
DWORD scanDirectory(const WCHAR *path, BOOL dirsOnly, int folderIcon, Entry **result, int *length)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW data;
    *result = NULL;
    *length = 0;
    if (!joinPath(pattern, path, L"*")) return ERROR_FILENAME_EXCED_RANGE;
    HANDLE h = FindFirstFileW(pattern, &data);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : err;
    }
    Entry *items = NULL;
    int n = 0, capacity = 0;
    DWORD err = ERROR_SUCCESS;
    do {
        BOOL folder = !!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if ((dirsOnly && !folder) || !wcscmp(data.cFileName, L".") ||
            !wcscmp(data.cFileName, L"..")) continue;
        if (n == capacity) {
            if (capacity > INT_MAX / 2) { err = ERROR_OUTOFMEMORY; break; }
            capacity = capacity ? capacity * 2 : 64;
            Entry *tmp = realloc(items, (size_t)capacity * sizeof *items);
            if (!tmp) { err = ERROR_OUTOFMEMORY; break; }
            items = tmp;
        }
        Entry *e = &items[n++];
        wcscpy(e->name, data.cFileName);
        e->folder = folder;
        e->modified = data.ftLastWriteTime;
        e->size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        e->icon = folder ? folderIcon : -1;
        e->pidl = NULL;
    } while (FindNextFileW(h, &data));
    if (!err) {
        err = GetLastError();
        if (err == ERROR_NO_MORE_FILES) err = ERROR_SUCCESS;
    }
    FindClose(h);
    if (err) { free(items); return err; }
    if (n > 1) qsort(items, n, sizeof *items, compare);
    *result = items;
    *length = n;
    return ERROR_SUCCESS;
}

DWORD scanDrives(Entry **items, int *n)
{
    DWORD mask = GetLogicalDrives();
    if (!mask) {
        DWORD err = GetLastError();
        return err ? err : ERROR_INVALID_DRIVE;
    }
    *items = calloc(26, sizeof **items);
    if (!*items) return ERROR_OUTOFMEMORY;
    *n = 0;
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        Entry *drive = &(*items)[(*n)++];
        wcscpy(drive->name, L"A:\\");
        drive->name[0] += i;
        drive->folder = TRUE;
        SHFILEINFOW info = {0};
        SHGetFileInfoW(drive->name, FILE_ATTRIBUTE_DIRECTORY, &info, sizeof info,
                       SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
        drive->icon = info.iIcon;
    }
    return ERROR_SUCCESS;
}

void freeEntries(Entry *items, int count)
{
    if (!items) return;
    for (int i = 0; i < count; ++i)
        CoTaskMemFree(items[i].pidl);
    free(items);
}
