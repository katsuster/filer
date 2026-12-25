#ifndef FILER_FILEOPS_H
#define FILER_FILEOPS_H
#include <windows.h>

DWORD createNewItem(const WCHAR *base, BOOL folder, WCHAR *path);
HRESULT putFiles(HWND owner, const WCHAR *paths, size_t chars, BOOL cut);
HRESULT pasteFiles(HWND owner, const WCHAR *folder);
HRESULT deleteFiles(HWND owner, const WCHAR *paths, BOOL recycle);
#endif
