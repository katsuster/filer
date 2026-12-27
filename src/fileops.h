#ifndef FILER_FILEOPS_H
#define FILER_FILEOPS_H
#include <windows.h>

typedef struct {
    BOOL (*resolve)(HWND target, POINT clientPt, WCHAR *destPath, void *context);
    void (*highlight)(HWND target, POINT clientPt, BOOL active, void *context);
    void (*completed)(HWND target, const WCHAR *destPath, BOOL moved, HRESULT hr, void *context);
    void *context;
} DropHandler;

DWORD createNewItem(const WCHAR *base, BOOL folder, WCHAR *path);
HRESULT putFiles(HWND owner, const WCHAR *paths, size_t chars, BOOL cut);
HRESULT pasteFiles(HWND owner, const WCHAR *folder);
HRESULT deleteFiles(HWND owner, const WCHAR *paths, BOOL recycle);
HRESULT dragFiles(HWND owner, HWND sourceList, POINT origin, const WCHAR *folder,
                  const WCHAR *paths, int count, BOOL rightButton, BOOL *moved);
HRESULT registerDropTarget(HWND target, HWND owner, const DropHandler *handler);
void revokeDropTarget(HWND target);
#endif
