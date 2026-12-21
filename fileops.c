#define _UNICODE
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include "fileops.h"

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

HRESULT pasteFiles(HWND owner, const WCHAR *folder)
{
    IDataObject *data = NULL;
    HRESULT hr = OleGetClipboard(&data);
    if (FAILED(hr)) return hr;
    BOOL move = wantsMove(data);
    DWORD sequence = GetClipboardSequenceNumber();
    IShellItem *dest = NULL;
    IFileOperation *op = NULL;
    hr = SHCreateItemFromParsingName(folder, NULL, &IID_IShellItem, (void **)&dest);
    if (SUCCEEDED(hr)) {
        hr = beginOperation(owner, FOF_ALLOWUNDO, &op);
        if (SUCCEEDED(hr)) {
            hr = move ? IFileOperation_MoveItems(op, (IUnknown *)data, dest)
                      : IFileOperation_CopyItems(op, (IUnknown *)data, dest);
        }
        IShellItem_Release(dest);
    }
    hr = finishOperation(op, hr);
    IDataObject_Release(data);
    // A new clipboard selection made during the move must survive.
    if (move && hr == S_OK && sequence && OpenClipboard(owner)) {
        if (GetClipboardSequenceNumber() == sequence) EmptyClipboard();
        CloseClipboard();
    }
    return hr;
}
