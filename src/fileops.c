#define _UNICODE
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdlib.h>
#include "fileops.h"
#include "selection.h"

DWORD createNewItem(const WCHAR *base, BOOL folder, WCHAR *path)
{
    if (!*base) return ERROR_PATH_NOT_FOUND;
    // Create atomically so a concurrent creator can never be overwritten.
    for (unsigned number = 1; number; ++number) {
        if (!newItemPath(path, base, folder, number)) return ERROR_FILENAME_EXCED_RANGE;
        if (folder) {
            if (CreateDirectoryW(path, NULL)) return ERROR_SUCCESS;
        } else {
            HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, NULL);
            if (file != INVALID_HANDLE_VALUE) {
                CloseHandle(file);
                return ERROR_SUCCESS;
            }
        }
        DWORD error = GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
        // Opening an existing directory as a file can report access denied.
        if (error == ERROR_ACCESS_DENIED && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
            continue;
        return error;
    }
    return ERROR_ALREADY_EXISTS;
}

/* CF_HDROP uses a double-NUL-terminated list of absolute paths. */
HRESULT putFiles(HWND owner, const WCHAR *paths, size_t chars, BOOL cut)
{
    UINT format = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (!format) return E_FAIL;
    HGLOBAL files = GlobalAlloc(GHND, sizeof(DROPFILES) + chars * sizeof(WCHAR));
    HGLOBAL effect = GlobalAlloc(GHND, sizeof(DWORD));
    DROPFILES *drop = files ? GlobalLock(files) : NULL;
    DWORD *value = effect ? GlobalLock(effect) : NULL;
    HRESULT hr = E_OUTOFMEMORY;
    if (drop) {
        drop->pFiles = sizeof *drop;
        drop->fWide = TRUE;
        memcpy(drop + 1, paths, chars * sizeof(WCHAR));
        GlobalUnlock(files);
    }
    if (value) {
        *value = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(effect);
    }
    if (drop && value) {
        hr = CLIPBRD_E_CANT_OPEN;
        if (OpenClipboard(owner)) {
            hr = E_FAIL;
            if (EmptyClipboard() && SetClipboardData(CF_HDROP, files)) {
                files = NULL;
                if (SetClipboardData(format, effect)) {
                    effect = NULL;
                    hr = S_OK;
                } else {
                    EmptyClipboard();
                }
            }
            CloseClipboard();
        }
    }
    if (effect) GlobalFree(effect);
    if (files) GlobalFree(files);
    return hr;
}

static HRESULT beginOperation(HWND owner, DWORD flags, IFileOperation **op)
{
    HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileOperation, (void **)op);
    if (SUCCEEDED(hr)) hr = IFileOperation_SetOwnerWindow(*op, owner);
    if (SUCCEEDED(hr)) hr = IFileOperation_SetOperationFlags(*op, flags);
    return hr;
}

/* Never perform a partially queued selection. */
static HRESULT finishOperation(IFileOperation *op, HRESULT hr)
{
    if (!op) return hr;
    if (SUCCEEDED(hr)) {
        BOOL aborted = TRUE;
        hr = IFileOperation_PerformOperations(op);
        if (SUCCEEDED(hr)) hr = IFileOperation_GetAnyOperationsAborted(op, &aborted);
        if (SUCCEEDED(hr) && aborted) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    IFileOperation_Release(op);
    return hr;
}

HRESULT deleteFiles(HWND owner, const WCHAR *paths, BOOL recycle)
{
    IFileOperation *op = NULL;
    DWORD flags = recycle ? FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING
                          : FOF_NOCONFIRMATION;
    HRESULT hr = beginOperation(owner, flags, &op);
    for (const WCHAR *p = paths; SUCCEEDED(hr) && *p; p += wcslen(p) + 1) {
        IShellItem *item = NULL;
        hr = SHCreateItemFromParsingName(p, NULL, &IID_IShellItem, (void **)&item);
        if (SUCCEEDED(hr)) {
            hr = IFileOperation_DeleteItem(op, item, NULL);
            IShellItem_Release(item);
        }
    }
    return finishOperation(op, hr);
}

static BOOL wantsMove(IDataObject *data)
{
    FORMATETC format = { .cfFormat = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT),
                         .dwAspect = DVASPECT_CONTENT, .lindex = -1, .tymed = TYMED_HGLOBAL };
    STGMEDIUM medium;
    if (!format.cfFormat || FAILED(IDataObject_GetData(data, &format, &medium))) return FALSE;
    BOOL move = FALSE;
    if (medium.tymed == TYMED_HGLOBAL && GlobalSize(medium.hGlobal) >= sizeof(DWORD)) {
        DWORD *effect = GlobalLock(medium.hGlobal);
        if (effect) {
            move = *effect == DROPEFFECT_MOVE;
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
    return move;
}

/* Snapshot CF_HDROP before calling the shell. Never hold the clipboard open
   across a progress dialog or retry a possibly partial move. */
static HRESULT pasteWithShell(HWND owner, const WCHAR *folder, BOOL *move, DWORD *sequence)
{
    WCHAR dest[MAX_PATH + 1] = {0};
    if (wcslen(folder) >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    wcscpy(dest, folder);
    if (!OpenClipboard(owner)) return CLIPBRD_E_CANT_OPEN;

    HRESULT hr = DV_E_FORMATETC;
    WCHAR *paths = NULL;
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    UINT count = drop ? DragQueryFileW(drop, 0xffffffff, NULL, 0) : 0;
    if (!count) goto done;
    paths = calloc((size_t)count * MAX_PATH + 1, sizeof(WCHAR));
    if (!paths) { hr = E_OUTOFMEMORY; goto done; }

    WCHAR *p = paths;
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        if (len >= MAX_PATH) { hr = HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE); goto done; }
        if (!len || DragQueryFileW(drop, i, p, MAX_PATH) != len ||
            PathIsRelativeW(p) || wcspbrk(p, L"*?")) goto done;
        p += len + 1;
    }
    UINT format = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    HGLOBAL effect = format ? GetClipboardData(format) : NULL;
    if (effect && GlobalSize(effect) >= sizeof(DWORD)) {
        DWORD *value = GlobalLock(effect);
        if (!value) goto done;
        *move = *value == DROPEFFECT_MOVE;
        GlobalUnlock(effect);
    }
    *sequence = GetClipboardSequenceNumber();
    hr = S_OK;
done:
    CloseClipboard();
    if (SUCCEEDED(hr)) {
        SHFILEOPSTRUCTW op = { .hwnd = owner, .wFunc = *move ? FO_MOVE : FO_COPY,
            .pFrom = paths, .pTo = dest, .fFlags = FOF_ALLOWUNDO };
        int result = SHFileOperationW(&op);
        if (op.fAnyOperationsAborted) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        else if (result) hr = E_FAIL;
    }
    free(paths);
    return hr;
}

static HRESULT pasteWithOle(HWND owner, const WCHAR *folder, BOOL *move, DWORD *sequence)
{
    IDataObject *data = NULL;
    HRESULT hr = OleGetClipboard(&data);
    if (FAILED(hr)) return hr;
    *move = wantsMove(data);
    *sequence = GetClipboardSequenceNumber();
    IShellItem *dest = NULL;
    IFileOperation *op = NULL;
    hr = SHCreateItemFromParsingName(folder, NULL, &IID_IShellItem, (void **)&dest);
    if (SUCCEEDED(hr)) {
        hr = beginOperation(owner, FOF_ALLOWUNDO, &op);
        if (SUCCEEDED(hr)) {
            hr = *move ? IFileOperation_MoveItems(op, (IUnknown *)data, dest)
                      : IFileOperation_CopyItems(op, (IUnknown *)data, dest);
        }
        IShellItem_Release(dest);
    }
    hr = finishOperation(op, hr);
    IDataObject_Release(data);
    return hr;
}

HRESULT pasteFiles(HWND owner, const WCHAR *folder)
{
    BOOL move = FALSE;
    DWORD sequence = 0;
    BOOL wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    HRESULT hr = wine ? pasteWithShell(owner, folder, &move, &sequence)
                      : pasteWithOle(owner, folder, &move, &sequence);
    // A new clipboard selection made during the move must survive.
    if (move && hr == S_OK && sequence && OpenClipboard(owner)) {
        if (GetClipboardSequenceNumber() == sequence) EmptyClipboard();
        CloseClipboard();
    }
    return hr;
}
