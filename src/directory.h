#ifndef FILER_DIRECTORY_H
#define FILER_DIRECTORY_H

#include <windows.h>

typedef struct {
    WCHAR name[MAX_PATH];
    FILETIME modified;
    ULONGLONG size;
    BOOL folder;
    int icon;
    void *pidl;
} Entry;

/* On success the caller owns the array, in folder-first natural name order. */
DWORD scanDirectory(const WCHAR *path, BOOL dirsOnly, int folderIcon, Entry **result, int *length);
DWORD scanDrives(Entry **items, int *n);
void freeEntries(Entry *items, int count);

#endif
