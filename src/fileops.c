#define _UNICODE
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <sherrors.h>
#include <shlwapi.h>
#include <limits.h>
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
        if (hr == COPYENGINE_E_USER_CANCELLED || hr == COPYENGINE_E_CANCELLED)
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (SUCCEEDED(hr)) hr = IFileOperation_GetAnyOperationsAborted(op, &aborted);
        if (SUCCEEDED(hr) && aborted) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    IFileOperation_Release(op);
    return hr;
}

static BOOL isWine(void)
{
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
}

static HRESULT deleteWithShell(HWND owner, const WCHAR *paths, BOOL recycle)
{
    FILEOP_FLAGS flags = FOF_NOCONFIRMATION | (recycle ? FOF_ALLOWUNDO | FOF_WANTNUKEWARNING : 0);
    SHFILEOPSTRUCTW op = { .hwnd = owner, .wFunc = FO_DELETE, .pFrom = paths, .fFlags = flags };
    int result = SHFileOperationW(&op);
    if (op.fAnyOperationsAborted) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return result ? E_FAIL : S_OK;
}

static HRESULT deleteWithOle(HWND owner, const WCHAR *paths, BOOL recycle)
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

HRESULT deleteFiles(HWND owner, const WCHAR *paths, BOOL recycle)
{
    return isWine() ? deleteWithShell(owner, paths, recycle)
                    : deleteWithOle(owner, paths, recycle);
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
    HRESULT hr = isWine() ? pasteWithShell(owner, folder, &move, &sequence)
                          : pasteWithOle(owner, folder, &move, &sequence);
    // A new clipboard selection made during the move must survive.
    if (move && hr == S_OK && sequence && OpenClipboard(owner)) {
        if (GetClipboardSequenceNumber() == sequence) EmptyClipboard();
        CloseClipboard();
    }
    return hr;
}

static void writeDropEffect(IDataObject *data, const WCHAR *name, DWORD effect)
{
    FORMATETC format = { .cfFormat = (CLIPFORMAT)RegisterClipboardFormatW(name),
                         .dwAspect = DVASPECT_CONTENT, .lindex = -1, .tymed = TYMED_HGLOBAL };
    if (!format.cfFormat) return;
    HGLOBAL mem = GlobalAlloc(GHND, sizeof(DWORD));
    if (!mem) return;
    DWORD *value = GlobalLock(mem);
    if (value) {
        *value = effect;
        GlobalUnlock(mem);
        STGMEDIUM medium = { .tymed = TYMED_HGLOBAL, .hGlobal = mem };
        if (SUCCEEDED(IDataObject_SetData(data, &format, &medium, TRUE))) return;
    }
    GlobalFree(mem);
}

static WCHAR *extractDropPaths(IDataObject *data)
{
    FORMATETC format = { .cfFormat = CF_HDROP, .dwAspect = DVASPECT_CONTENT,
                         .lindex = -1, .tymed = TYMED_HGLOBAL };
    STGMEDIUM medium;
    if (FAILED(IDataObject_GetData(data, &format, &medium))) return NULL;
    WCHAR *paths = NULL;
    if (medium.tymed == TYMED_HGLOBAL) {
        HDROP drop = (HDROP)GlobalLock(medium.hGlobal);
        if (drop) {
            UINT count = DragQueryFileW(drop, 0xffffffff, NULL, 0);
            if (count) {
                paths = calloc((size_t)count * MAX_PATH + 1, sizeof(WCHAR));
                if (paths) {
                    WCHAR *p = paths;
                    for (UINT i = 0; i < count; ++i) {
                        UINT len = DragQueryFileW(drop, i, NULL, 0);
                        if (!len || len >= MAX_PATH || DragQueryFileW(drop, i, p, MAX_PATH) != len ||
                            PathIsRelativeW(p) || wcspbrk(p, L"*?")) {
                            free(paths);
                            paths = NULL;
                            break;
                        }
                        p += len + 1;
                    }
                }
            }
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
    return paths;
}

static BOOL analyzeDrop(const WCHAR *paths, const WCHAR *dest, BOOL *sameDrive, BOOL *sameParent)
{
    if (!paths || !*paths || !dest || !*dest) return FALSE;
    int destDrive = PathGetDriveNumberW(dest);
    BOOL allSameDrive = destDrive >= 0;
    BOOL allSameParent = TRUE;
    for (const WCHAR *p = paths; *p; p += wcslen(p) + 1) {
        if (PathIsPrefixW(p, dest)) return FALSE;
        if (allSameDrive && PathGetDriveNumberW(p) != destDrive) allSameDrive = FALSE;
        if (allSameParent) {
            WCHAR parent[MAX_PATH];
            lstrcpynW(parent, p, ARRAYSIZE(parent));
            PathRemoveFileSpecW(parent);
            if (_wcsicmp(parent, dest)) allSameParent = FALSE;
        }
    }
    *sameDrive = allSameDrive;
    *sameParent = allSameParent;
    return TRUE;
}

static DWORD chooseDropEffect(DWORD keyState, DWORD allowed, BOOL sameDrive, BOOL sameParent)
{
    allowed &= DROPEFFECT_COPY | DROPEFFECT_MOVE;
    if (!allowed) return DROPEFFECT_NONE;
    BOOL ctrl = (keyState & MK_CONTROL) != 0;
    BOOL shift = (keyState & MK_SHIFT) != 0;
    DWORD effect;
    if (ctrl && !shift)
        effect = (allowed & DROPEFFECT_COPY) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    else if (shift && !ctrl)
        effect = (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
    else if (sameDrive)
        effect = (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    else
        effect = (allowed & DROPEFFECT_COPY) ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
    if (effect == DROPEFFECT_MOVE && sameParent) return DROPEFFECT_NONE;
    return effect;
}

static DWORD showDropMenu(HWND owner, POINT screen, DWORD allowed, DWORD preferred, BOOL sameParent)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return DROPEFFECT_NONE;
    BOOL canCopy = (allowed & DROPEFFECT_COPY) != 0;
    BOOL canMove = (allowed & DROPEFFECT_MOVE) != 0 && !sameParent;
    AppendMenuW(menu, MF_STRING | (canCopy ? MF_ENABLED : MF_GRAYED), 1, L"ここにコピー(&C)");
    AppendMenuW(menu, MF_STRING | (canMove ? MF_ENABLED : MF_GRAYED), 2, L"ここに移動(&M)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 3, L"キャンセル");
    if (preferred == DROPEFFECT_MOVE && canMove) SetMenuDefaultItem(menu, 2, FALSE);
    else if (canCopy) SetMenuDefaultItem(menu, 1, FALSE);
    SetForegroundWindow(owner);
    UINT choice = (UINT)TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON |
                                       TPM_RETURNCMD | TPM_NONOTIFY,
                                       screen.x, screen.y, 0, owner, NULL);
    DestroyMenu(menu);
    if (choice == 1) return DROPEFFECT_COPY;
    if (choice == 2) return DROPEFFECT_MOVE;
    return DROPEFFECT_NONE;
}

static HRESULT dropWithShell(HWND owner, const WCHAR *paths, const WCHAR *dest,
                             BOOL move, DWORD flags)
{
    WCHAR destBuf[MAX_PATH + 1] = {0};
    if (wcslen(dest) >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    wcscpy(destBuf, dest);
    SHFILEOPSTRUCTW op = { .hwnd = owner, .wFunc = move ? FO_MOVE : FO_COPY,
        .pFrom = paths, .pTo = destBuf, .fFlags = (FILEOP_FLAGS)flags };
    int result = SHFileOperationW(&op);
    if (op.fAnyOperationsAborted) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return result ? E_FAIL : S_OK;
}

static HRESULT dropWithOle(HWND owner, IDataObject *data, const WCHAR *dest,
                           BOOL move, DWORD flags)
{
    IShellItem *folder = NULL;
    IFileOperation *op = NULL;
    HRESULT hr = SHCreateItemFromParsingName(dest, NULL, &IID_IShellItem, (void **)&folder);
    if (SUCCEEDED(hr)) {
        hr = beginOperation(owner, flags, &op);
        if (SUCCEEDED(hr)) {
            hr = move ? IFileOperation_MoveItems(op, (IUnknown *)data, folder)
                      : IFileOperation_CopyItems(op, (IUnknown *)data, folder);
        }
        IShellItem_Release(folder);
    }
    return finishOperation(op, hr);
}

static HRESULT performDrop(HWND owner, IDataObject *data, const WCHAR *paths,
                           const WCHAR *dest, BOOL move, BOOL renameCollision)
{
    DWORD flags = FOF_ALLOWUNDO | (renameCollision ? FOF_RENAMEONCOLLISION : 0);
    return isWine() ? dropWithShell(owner, paths, dest, move, flags)
                    : dropWithOle(owner, data, dest, move, flags);
}

typedef struct {
    IDropTarget iface;
    LONG refs;
    HWND target;
    HWND owner;
    DropHandler handler;
    IDropTargetHelper *helper;
    WCHAR *paths;
    BOOL rightDrag;
} DropTarget;

static void clearDropState(DropTarget *dt)
{
    free(dt->paths);
    dt->paths = NULL;
    dt->rightDrag = FALSE;
    if (dt->handler.highlight)
        dt->handler.highlight(dt->target, (POINT){0}, FALSE, dt->handler.context);
}

static HRESULT STDMETHODCALLTYPE dropTargetQueryInterface(IDropTarget *self, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget)) {
        *out = self;
        IDropTarget_AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dropTargetAddRef(IDropTarget *self)
{
    DropTarget *dt = (DropTarget *)self;
    return (ULONG)InterlockedIncrement(&dt->refs);
}

static ULONG STDMETHODCALLTYPE dropTargetRelease(IDropTarget *self)
{
    DropTarget *dt = (DropTarget *)self;
    ULONG refs = (ULONG)InterlockedDecrement(&dt->refs);
    if (!refs) {
        free(dt->paths);
        if (dt->helper) IDropTargetHelper_Release(dt->helper);
        free(dt);
    }
    return refs;
}

static BOOL isRecycleTarget(const WCHAR *dest)
{
    return dest && !wcscmp(dest, RECYCLE_BIN_TARGET);
}

static DWORD updateDropOver(DropTarget *dt, DWORD keyState, POINTL pt, DWORD allowed)
{
    POINT client = { pt.x, pt.y };
    ScreenToClient(dt->target, &client);
    if (dt->handler.highlight)
        dt->handler.highlight(dt->target, client, dt->paths != NULL, dt->handler.context);
    if (!dt->paths || !dt->handler.resolve) return DROPEFFECT_NONE;
    WCHAR dest[MAX_PATH];
    BOOL sameDrive = FALSE, sameParent = FALSE;
    if (!dt->handler.resolve(dt->target, client, dest, dt->handler.context))
        return DROPEFFECT_NONE;
    if (isRecycleTarget(dest))
        return (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
    if (!analyzeDrop(dt->paths, dest, &sameDrive, &sameParent))
        return DROPEFFECT_NONE;
    if (dt->rightDrag) {
        DWORD copy = allowed & DROPEFFECT_COPY;
        DWORD move = sameParent ? 0 : (allowed & DROPEFFECT_MOVE);
        return sameDrive ? (move ? move : copy) : (copy ? copy : move);
    }
    return chooseDropEffect(keyState, allowed, sameDrive, sameParent);
}

static HRESULT STDMETHODCALLTYPE dropTargetDragEnter(IDropTarget *self, IDataObject *data,
                                                     DWORD keyState, POINTL pt, DWORD *effect)
{
    DropTarget *dt = (DropTarget *)self;
    free(dt->paths);
    dt->paths = data ? extractDropPaths(data) : NULL;
    dt->rightDrag = (keyState & MK_RBUTTON) != 0;
    *effect = updateDropOver(dt, keyState, pt, *effect);
    if (dt->helper) {
        POINT p = { pt.x, pt.y };
        IDropTargetHelper_DragEnter(dt->helper, dt->target, data, &p, *effect);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dropTargetDragOver(IDropTarget *self, DWORD keyState,
                                                    POINTL pt, DWORD *effect)
{
    DropTarget *dt = (DropTarget *)self;
    if (keyState & MK_RBUTTON) dt->rightDrag = TRUE;
    *effect = updateDropOver(dt, keyState, pt, *effect);
    if (dt->helper) {
        POINT p = { pt.x, pt.y };
        IDropTargetHelper_DragOver(dt->helper, &p, *effect);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dropTargetDragLeave(IDropTarget *self)
{
    DropTarget *dt = (DropTarget *)self;
    clearDropState(dt);
    if (dt->helper) IDropTargetHelper_DragLeave(dt->helper);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dropTargetDrop(IDropTarget *self, IDataObject *data,
                                                DWORD keyState, POINTL pt, DWORD *effect)
{
    DropTarget *dt = (DropTarget *)self;
    POINT screen = { pt.x, pt.y };
    POINT client = screen;
    ScreenToClient(dt->target, &client);

    WCHAR dest[MAX_PATH];
    BOOL sameDrive = FALSE, sameParent = FALSE;
    DWORD allowed = *effect;
    DWORD chosen = DROPEFFECT_NONE;
    BOOL recycle = FALSE;
    BOOL resolved = dt->paths && dt->handler.resolve &&
                    dt->handler.resolve(dt->target, client, dest, dt->handler.context);
    if (resolved && isRecycleTarget(dest)) {
        recycle = TRUE;
        if (allowed & DROPEFFECT_MOVE) chosen = DROPEFFECT_MOVE;
    } else if (resolved && analyzeDrop(dt->paths, dest, &sameDrive, &sameParent)) {
        DWORD preferred = chooseDropEffect(keyState, allowed, sameDrive, sameParent);
        if (dt->rightDrag) {
            if (dt->helper) IDropTargetHelper_Show(dt->helper, FALSE);
            chosen = showDropMenu(dt->owner, screen, allowed, preferred, sameParent);
        } else {
            chosen = preferred;
        }
    }

    if (dt->helper) IDropTargetHelper_Drop(dt->helper, data, &screen, chosen);
    if (dt->handler.highlight)
        dt->handler.highlight(dt->target, client, FALSE, dt->handler.context);

    WCHAR *paths = dt->paths;
    dt->paths = NULL;
    dt->rightDrag = FALSE;

    *effect = DROPEFFECT_NONE;
    if (chosen == DROPEFFECT_COPY || chosen == DROPEFFECT_MOVE) {
        BOOL move = chosen == DROPEFFECT_MOVE;
        HRESULT hr = recycle ? deleteFiles(dt->owner, paths, TRUE)
                             : performDrop(dt->owner, data, paths, dest, move, !move && sameParent);
        if (SUCCEEDED(hr)) {
            *effect = chosen;
            writeDropEffect(data, CFSTR_PERFORMEDDROPEFFECT, chosen);
            writeDropEffect(data, CFSTR_LOGICALPERFORMEDDROPEFFECT, chosen);
        }
        if (dt->handler.completed)
            dt->handler.completed(dt->target, dest, move, hr, dt->handler.context);
    }
    free(paths);
    return S_OK;
}

static IDropTargetVtbl dropTargetVtbl = {
    dropTargetQueryInterface,
    dropTargetAddRef,
    dropTargetRelease,
    dropTargetDragEnter,
    dropTargetDragOver,
    dropTargetDragLeave,
    dropTargetDrop
};

HRESULT registerDropTarget(HWND target, HWND owner, const DropHandler *handler)
{
    if (!target || !handler) return E_INVALIDARG;
    DropTarget *dt = calloc(1, sizeof *dt);
    if (!dt) return E_OUTOFMEMORY;
    dt->iface.lpVtbl = &dropTargetVtbl;
    dt->refs = 1;
    dt->target = target;
    dt->owner = owner;
    dt->handler = *handler;
    CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER,
                     &IID_IDropTargetHelper, (void **)&dt->helper);
    HRESULT hr = RegisterDragDrop(target, &dt->iface);
    IDropTarget_Release(&dt->iface);
    return hr;
}

void revokeDropTarget(HWND target)
{
    if (target) RevokeDragDrop(target);
}

static HRESULT openRecycleFolder(IShellFolder **outFolder, PIDLIST_ABSOLUTE *outPidl)
{
    *outFolder = NULL;
    if (outPidl) *outPidl = NULL;
    IShellFolder *desktop = NULL;
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr = SHGetDesktopFolder(&desktop);
    if (SUCCEEDED(hr))
        hr = SHGetSpecialFolderLocation(NULL, CSIDL_BITBUCKET, &pidl);
    if (SUCCEEDED(hr))
        hr = IShellFolder_BindToObject(desktop, pidl, NULL, &IID_IShellFolder, (void **)outFolder);
    if (desktop) IShellFolder_Release(desktop);
    if (SUCCEEDED(hr) && outPidl) *outPidl = pidl;
    else CoTaskMemFree(pidl);
    return hr;
}

static int compareRecycleEntries(const void *a, const void *b)
{
    const Entry *x = a, *y = b;
    if (x->folder != y->folder) return y->folder - x->folder;
    return StrCmpLogicalW(x->name, y->name);
}

DWORD scanRecycleBin(int folderIcon, Entry **result, int *length)
{
    *result = NULL;
    *length = 0;
    IShellFolder *bin = NULL;
    PIDLIST_ABSOLUTE binPidl = NULL;
    IEnumIDList *enumerator = NULL;
    HRESULT hr = openRecycleFolder(&bin, &binPidl);
    if (SUCCEEDED(hr)) {
        hr = IShellFolder_EnumObjects(bin, NULL,
            SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &enumerator);
    }
    if (FAILED(hr) || !enumerator) {
        if (bin) IShellFolder_Release(bin);
        CoTaskMemFree(binPidl);
        return SUCCEEDED(hr) ? ERROR_SUCCESS : (DWORD)hr;
    }

    Entry *items = NULL;
    int n = 0, capacity = 0;
    DWORD err = ERROR_SUCCESS;
    PITEMID_CHILD child = NULL;
    ULONG fetched = 0;
    while (IEnumIDList_Next(enumerator, 1, &child, &fetched) == S_OK && fetched == 1) {
        if (n == capacity) {
            if (capacity > INT_MAX / 2) {
                CoTaskMemFree(child);
                err = ERROR_OUTOFMEMORY;
                break;
            }
            capacity = capacity ? capacity * 2 : 64;
            Entry *tmp = realloc(items, (size_t)capacity * sizeof *items);
            if (!tmp) {
                CoTaskMemFree(child);
                err = ERROR_OUTOFMEMORY;
                break;
            }
            items = tmp;
        }
        Entry *e = &items[n++];
        memset(e, 0, sizeof *e);
        STRRET str;
        if (SUCCEEDED(IShellFolder_GetDisplayNameOf(bin, child, SHGDN_NORMAL, &str)))
            StrRetToBufW(&str, child, e->name, ARRAYSIZE(e->name));
        WIN32_FIND_DATAW fd = {0};
        if (SUCCEEDED(SHGetDataFromIDListW(bin, child, SHGDFIL_FINDDATA, &fd, sizeof fd))) {
            e->folder = !!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
            e->modified = fd.ftLastWriteTime;
            e->size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        } else {
            WCHAR realPath[MAX_PATH] = L"";
            WIN32_FILE_ATTRIBUTE_DATA attr = {0};
            if (SUCCEEDED(IShellFolder_GetDisplayNameOf(bin, child, SHGDN_FORPARSING, &str)) &&
                SUCCEEDED(StrRetToBufW(&str, child, realPath, ARRAYSIZE(realPath))) &&
                GetFileAttributesExW(realPath, GetFileExInfoStandard, &attr)) {
                e->folder = !!(attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
                e->modified = attr.ftLastWriteTime;
                e->size = ((ULONGLONG)attr.nFileSizeHigh << 32) | attr.nFileSizeLow;
            } else {
                SFGAOF attrs = SFGAO_FOLDER;
                if (SUCCEEDED(IShellFolder_GetAttributesOf(bin, 1, (PCUITEMID_CHILD_ARRAY)&child, &attrs)))
                    e->folder = !!(attrs & SFGAO_FOLDER);
            }
        }
        e->icon = e->folder ? folderIcon : -1;
        PIDLIST_ABSOLUTE full = ILCombine(binPidl, child);
        if (full) {
            SHFILEINFOW info = {0};
            if (SHGetFileInfoW((LPCWSTR)full, 0, &info, sizeof info,
                               SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
                e->icon = info.iIcon;
            CoTaskMemFree(full);
        }
        e->pidl = child;
    }
    IEnumIDList_Release(enumerator);
    IShellFolder_Release(bin);
    CoTaskMemFree(binPidl);
    if (err) {
        freeEntries(items, n);
        return err;
    }
    if (n > 1) qsort(items, (size_t)n, sizeof *items, compareRecycleEntries);
    *result = items;
    *length = n;
    return ERROR_SUCCESS;
}

BOOL recycleBinHasItems(void)
{
    SHQUERYRBINFO info = { .cbSize = sizeof info };
    return SHQueryRecycleBinW(NULL, &info) == S_OK && info.i64NumItems > 0;
}

HRESULT emptyRecycleBin(HWND owner)
{
    return SHEmptyRecycleBinW(owner, NULL, 0);
}

HRESULT invokeRecycleVerb(HWND owner, void *const *pidls, int count, const char *verb)
{
    if (!pidls || count <= 0 || !verb) return E_INVALIDARG;
    IShellFolder *bin = NULL;
    HRESULT hr = openRecycleFolder(&bin, NULL);
    if (FAILED(hr)) return hr;
    IContextMenu *menu = NULL;
    hr = IShellFolder_GetUIObjectOf(bin, owner, (UINT)count, (PCUITEMID_CHILD_ARRAY)pidls,
                                    &IID_IContextMenu, NULL, (void **)&menu);
    if (SUCCEEDED(hr)) {
        HMENU popup = CreatePopupMenu();
        if (popup) {
            hr = IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, CMF_NORMAL);
            if (SUCCEEDED(hr)) {
                CMINVOKECOMMANDINFOEX info = {
                    .cbSize = sizeof info,
                    .hwnd = owner,
                    .lpVerb = verb,
                    .nShow = SW_SHOWNORMAL
                };
                hr = IContextMenu_InvokeCommand(menu, (LPCMINVOKECOMMANDINFO)&info);
            }
            DestroyMenu(popup);
        } else {
            hr = E_OUTOFMEMORY;
        }
        IContextMenu_Release(menu);
    }
    IShellFolder_Release(bin);
    return hr;
}
