#ifndef FILER_FILEOPS_H
#define FILER_FILEOPS_H
#include <windows.h>

enum { FILE_COPY = 301, FILE_CUT, FILE_PASTE, FILE_RECYCLE, FILE_ERASE };

HRESULT putFiles(HWND owner, const WCHAR *paths, size_t chars, BOOL cut);
HRESULT pasteFiles(HWND owner, const WCHAR *folder);
HRESULT deleteFiles(HWND owner, const WCHAR *paths, BOOL recycle);
#endif
