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

static DWORD readDropEffect(IDataObject *data, const WCHAR *name)
{
    FORMATETC format = { .cfFormat = (CLIPFORMAT)RegisterClipboardFormatW(name),
                         .dwAspect = DVASPECT_CONTENT, .lindex = -1, .tymed = TYMED_HGLOBAL };
    STGMEDIUM medium;
    if (!format.cfFormat || FAILED(IDataObject_GetData(data, &format, &medium)))
        return DROPEFFECT_NONE;
    DWORD value = DROPEFFECT_NONE;
    if (medium.tymed == TYMED_HGLOBAL && GlobalSize(medium.hGlobal) >= sizeof(DWORD)) {
        DWORD *effect = GlobalLock(medium.hGlobal);
        if (effect) {
            value = *effect;
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
    return value;
}

static BOOL wantsMove(IDataObject *data)
{
    return readDropEffect(data, CFSTR_PREFERREDDROPEFFECT) == DROPEFFECT_MOVE;
}

static BOOL performedMove(IDataObject *data, DWORD effect)
{
    if (effect == DROPEFFECT_MOVE) return TRUE;
    // Explorer uses an optimized move that may return DROPEFFECT_NONE in *pdwEffect.
    DWORD logical = readDropEffect(data, CFSTR_LOGICALPERFORMEDDROPEFFECT);
    if (logical != DROPEFFECT_NONE) return (logical & DROPEFFECT_MOVE) != 0;
    return (readDropEffect(data, CFSTR_PERFORMEDDROPEFFECT) & DROPEFFECT_MOVE) != 0;
}

typedef struct {
    IDropSource iface;
    LONG refs;
    DWORD button;
} DropSource;

static HRESULT STDMETHODCALLTYPE dropSourceQueryInterface(IDropSource *self, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropSource)) {
        *out = self;
        IDropSource_AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dropSourceAddRef(IDropSource *self)
{
    DropSource *source = (DropSource *)self;
    return (ULONG)InterlockedIncrement(&source->refs);
}

static ULONG STDMETHODCALLTYPE dropSourceRelease(IDropSource *self)
{
    DropSource *source = (DropSource *)self;
    ULONG refs = (ULONG)InterlockedDecrement(&source->refs);
    if (!refs) free(source);
    return refs;
}

static HRESULT STDMETHODCALLTYPE dropSourceQueryContinue(IDropSource *self, BOOL escape, DWORD keyState)
{
    DropSource *source = (DropSource *)self;
    if (escape) return DRAGDROP_S_CANCEL;
    DWORD other = source->button == MK_LBUTTON ? MK_RBUTTON : MK_LBUTTON;
    if (keyState & other) return DRAGDROP_S_CANCEL;
    if (!(keyState & source->button)) return DRAGDROP_S_DROP;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dropSourceGiveFeedback(IDropSource *self, DWORD effect)
{
    (void)self;
    (void)effect;
    return DRAGDROP_S_USEDEFAULTCURSORS;
}

static IDropSourceVtbl dropSourceVtbl = {
    dropSourceQueryInterface,
    dropSourceAddRef,
    dropSourceRelease,
    dropSourceQueryContinue,
    dropSourceGiveFeedback
};

static HRESULT createFileDataObject(HWND owner, const WCHAR *folder, const WCHAR *paths,
                                    int count, IDataObject **out)
{
    *out = NULL;
    if (!folder || !*folder || count <= 0) return E_INVALIDARG;
    PIDLIST_ABSOLUTE folderPidl = NULL;
    IShellFolder *shellFolder = NULL;
    PITEMID_CHILD *children = NULL;
    int built = 0;

    HRESULT hr = SHParseDisplayName(folder, NULL, &folderPidl, 0, NULL);
    if (SUCCEEDED(hr))
        hr = SHBindToObject(NULL, folderPidl, NULL, &IID_IShellFolder, (void **)&shellFolder);
    if (SUCCEEDED(hr)) {
        children = calloc((size_t)count, sizeof *children);
        if (!children) hr = E_OUTOFMEMORY;
    }
    for (const WCHAR *p = paths; SUCCEEDED(hr) && *p && built < count; p += wcslen(p) + 1) {
        WCHAR name[MAX_PATH];
        lstrcpynW(name, PathFindFileNameW(p), ARRAYSIZE(name));
        hr = IShellFolder_ParseDisplayName(shellFolder, NULL, NULL, name, NULL,
                                           &children[built], NULL);
        if (SUCCEEDED(hr)) ++built;
    }
    if (SUCCEEDED(hr) && built != count) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        hr = IShellFolder_GetUIObjectOf(shellFolder, owner, (UINT)built,
                                        (PCUITEMID_CHILD_ARRAY)children, &IID_IDataObject, NULL,
                                        (void **)out);
    }
    for (int i = 0; i < built; ++i) CoTaskMemFree(children[i]);
    free(children);
    if (shellFolder) IShellFolder_Release(shellFolder);
    CoTaskMemFree(folderPidl);
    return hr;
}

HRESULT dragFiles(HWND owner, HWND sourceList, POINT origin, const WCHAR *folder,
                  const WCHAR *paths, int count, BOOL rightButton, BOOL *moved)
{
    if (moved) *moved = FALSE;
    IDataObject *data = NULL;
    HRESULT hr = createFileDataObject(owner, folder, paths, count, &data);
    if (FAILED(hr)) return hr;

    DropSource *source = calloc(1, sizeof *source);
    if (!source) {
        IDataObject_Release(data);
        return E_OUTOFMEMORY;
    }
    source->iface.lpVtbl = &dropSourceVtbl;
    source->refs = 1;
    source->button = rightButton ? MK_RBUTTON : MK_LBUTTON;

    IDragSourceHelper *helper = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IDragSourceHelper, (void **)&helper))) {
        IDragSourceHelper_InitializeFromWindow(helper, sourceList, &origin, data);
        IDragSourceHelper_Release(helper);
    }

    DWORD effect = DROPEFFECT_NONE;
    hr = DoDragDrop(data, &source->iface, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK,
                    &effect);
    if (hr == DRAGDROP_S_DROP && moved)
        *moved = performedMove(data, effect);

    IDropSource_Release(&source->iface);
    IDataObject_Release(data);
    return hr;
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
