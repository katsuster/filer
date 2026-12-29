#define _UNICODE
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <sherrors.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource.h"
#include "menu.h"
#include "fileops.h"
#include "selection.h"
#include "history.h"
#include "directory.h"
#include "settings.h"
#include "tree.h"
#include "list.h"
#include "filer.h"

static HWND window, tree, list, status;
static HWND previousFocus;
static Entry *entries;
static int count, folders, folderIcon, split, dpi;
static WCHAR current[MAX_PATH];
static History history;
// The keyboard cursor may move independently of the directory shown in the list.
static HTREEITEM currentNode;
static BOOL dragging;

const WCHAR *currentPath(void)
{
    return current;
}

int px(int v) { return MulDiv(v, dpi, 96); }
int unpx(int v) { return MulDiv(v, 96, dpi); }

void report(const WCHAR *path, DWORD code)
{
    WCHAR reason[512] = L"", msg[1024];
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, code, 0, reason, ARRAYSIZE(reason), NULL);
    swprintf(msg, ARRAYSIZE(msg), L"%ls\n\n%ls (%lu)", path, reason, code);
    MessageBoxW(window, msg, L"filer", MB_OK | MB_ICONWARNING);
}

#define WM_UPDATE_SELECTION (WM_APP + 1)
#define WM_SAVE_COLUMNS (WM_APP + 3)
static BOOL selectionUpdatePending, columnsSavePending;

void requestStatusUpdate(void)
{
    // Coalesce notifications from a single multi-selection gesture.
    if (!selectionUpdatePending)
        selectionUpdatePending = PostMessageW(window, WM_UPDATE_SELECTION, 0, 0);
}

void requestColumnsSave(void)
{
    if (!columnsSavePending)
        columnsSavePending = PostMessageW(window, WM_SAVE_COLUMNS, 0, 0);
}

static void updateStatus(void)
{
    WCHAR summary[128], size[64];
    unsigned selected = ListView_GetSelectedCount(list);
    BOOL recycle = currentNode == treeRecycleBin();
    if (current[0] || recycle) {
        StrFormatByteSizeW(selectedBytes(nextSelected), size, ARRAYSIZE(size));
        swprintf(summary, ARRAYSIZE(summary), L"  フォルダー %d    ファイル %d    選択 %u 件    合計 %ls",
                 folders, count - folders, selected, size);
    } else {
        swprintf(summary, ARRAYSIZE(summary), L"  ドライブ %d    選択 %u 件", count, selected);
    }
    const WCHAR *label = current[0] ? current : recycle ? RECYCLE_BIN_LABEL : COMPUTER_LABEL;
    SendMessageW(status, SB_SETTEXTW, 0, (LPARAM)label);
    SendMessageW(status, SB_SETTEXTW, 1, (LPARAM)summary);
}

static void updateTitle(const WCHAR *name)
{
    WCHAR title[MAX_PATH + ARRAYSIZE(L" - filer")];
    swprintf(title, ARRAYSIZE(title), L"%ls - filer", name);
    SetWindowTextW(window, title);
}

typedef enum { VISIT_FOLDER, RELOAD_FOLDER, AFTER_PASTE } Navigation;

static BOOL navigate(HTREEITEM node, Navigation action)
{
    // An empty current path denotes a virtual view (Computer or Recycle Bin).
    WCHAR path[MAX_PATH] = L"";
    BOOL computer = node == treeComputer();
    BOOL recycle = node == treeRecycleBin();
    if (!computer && !recycle && !nodePath(node, path)) {
        report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    Entry *items;
    int n;
    const WCHAR *label = computer ? COMPUTER_LABEL : recycle ? RECYCLE_BIN_LABEL : path;
    DWORD err = computer ? scanDrives(&items, &n)
              : recycle ? scanRecycleBin(folderIcon, &items, &n)
              : scanDirectory(path, FALSE, folderIcon, &items, &n);
    if (err) { report(label, err); return FALSE; }
    if (!listSetEntries(items, n, computer)) {
        freeEntries(items, n);
        report(label, ERROR_OUTOFMEMORY);
        return FALSE;
    }
    freeEntries(entries, count);
    entries = items;
    count = n;
    folders = 0;
    while (folders < n && entries[folders].folder) ++folders;
    if (currentNode != node) {
        if (currentNode) TreeView_SetItemState(tree, currentNode, 0, TVIS_BOLD);
        currentNode = node;
        TreeView_SetItemState(tree, currentNode, TVIS_BOLD, TVIS_BOLD);
    }
    wcscpy(current, path);
    if (action == VISIT_FOLDER) historyRecord(&history, recycle ? RECYCLE_BIN_TARGET : current);
    WCHAR name[MAX_PATH];
    nodeName(node, name);
    updateTitle(name);
    if (action == RELOAD_FOLDER && !recycle) populateTree(node, entries, count);
    if (action == AFTER_PASTE && !recycle) mergeTreeFolders(node, entries, folders, NULL);
    if (recycle) treeUpdateRecycleIcon();
    updateStatus();
    return TRUE;
}

static void openControlPanel(void)
{
    SHELLEXECUTEINFOW info = { .cbSize = sizeof info, .hwnd = window,
        .fMask = SEE_MASK_FLAG_NO_UI, .lpFile = L"control.exe", .nShow = SW_SHOWNORMAL };
    if (!ShellExecuteExW(&info)) report(CONTROL_PANEL_LABEL, GetLastError());
}

BOOL openNode(HTREEITEM node)
{
    if (node == treeControlPanel()) {
        openControlPanel();
        return FALSE;
    }
    if (!node || (node != currentNode && !navigate(node, VISIT_FOLDER))) return FALSE;
    if (TreeView_GetSelection(tree) != node) TreeView_SelectItem(tree, node);
    TreeView_EnsureVisible(tree, node);
    return TRUE;
}

/* NULL denotes the virtual computer view. Keep the working directory unchanged. */
static void launchFiler(const WCHAR *path)
{
    WCHAR exe[MAX_PATH], command[MAX_PATH * 2 + 32];
    DWORD len = GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    if (!len || len >= ARRAYSIZE(exe)) {
        report(L"filer", len ? ERROR_FILENAME_EXCED_RANGE : GetLastError());
        return;
    }
    if (path && !wcscmp(path, RECYCLE_BIN_TARGET)) {
        swprintf(command, ARRAYSIZE(command), L"\"%ls\" --recycle", exe);
    } else if (path) {
        // A drive root ends in a backslash immediately before the closing quote.
        const WCHAR *escape = *path && path[wcslen(path) - 1] == L'\\' ? L"\\" : L"";
        swprintf(command, ARRAYSIZE(command), L"\"%ls\" --folder \"%ls%ls\"", exe, path, escape);
    } else {
        swprintf(command, ARRAYSIZE(command), L"\"%ls\" --computer", exe);
    }
    STARTUPINFOW startup = { .cb = sizeof startup };
    PROCESS_INFORMATION process;
    if (!CreateProcessW(exe, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        report(exe, GetLastError());
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

static void launchTreeNode(HTREEITEM node)
{
    WCHAR path[MAX_PATH];
    if (!node) return;
    if (node == treeControlPanel()) openControlPanel();
    else if (node == treeComputer()) launchFiler(NULL);
    else if (node == treeRecycleBin()) launchFiler(RECYCLE_BIN_TARGET);
    else if (nodePath(node, path)) launchFiler(path);
    else report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE);
}

void openEntry(int index, bool separate)
{
    const Entry *e = listEntry(index);
    if (!e) return;
    if (currentNode == treeRecycleBin()) {
        if (e->pidl) invokeRecycleVerb(window, &e->pidl, 1, "properties");
        return;
    }
    WCHAR path[MAX_PATH];
    if (!joinPath(path, current, e->name)) { report(current, ERROR_FILENAME_EXCED_RANGE); return; }
    if (!e->folder) {
        SHELLEXECUTEINFOW info = { .cbSize = sizeof info, .hwnd = window,
            .fMask = SEE_MASK_FLAG_NO_UI, .lpFile = path, .lpDirectory = current,
            .nShow = SW_SHOWNORMAL };
        if (!ShellExecuteExW(&info)) report(path, GetLastError());
        return;
    }
    if (separate) {
        launchFiler(path);
        return;
    }
    HTREEITEM child = findChildNode(currentNode, e->name, entries, count);
    if (child) openNode(child);
    else report(path, ERROR_OUTOFMEMORY);
}

static void copyPath(const WCHAR *path)
{
    size_t bytes = (wcslen(path) + 1) * sizeof(WCHAR);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *dest = data ? GlobalLock(data) : NULL;
    if (dest) {
        memcpy(dest, path, bytes);
        GlobalUnlock(data);
        if (OpenClipboard(window)) {
            BOOL copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
            CloseClipboard();
            if (copied) return; // The clipboard now owns data.
        }
    }
    if (data) GlobalFree(data);
    MessageBoxW(window, L"パスをクリップボードにコピーできませんでした。", L"filer", MB_ICONWARNING);
}

// A tree item handle may be replaced between Cut and Paste.
static WCHAR transferFolder[MAX_PATH];
static DWORD transferSequence;
static BOOL transferCut;

static BOOL hasTreeTransfer(void)
{
    return transferSequence && transferSequence == GetClipboardSequenceNumber();
}

static BOOL canPaste(const WCHAR *destination)
{
    if (!destination || !*destination || !IsClipboardFormatAvailable(CF_HDROP)) return FALSE;
    return !hasTreeTransfer() || !PathIsPrefixW(transferFolder, destination);
}

static BOOL confirmDelete(const WCHAR *paths, int n, BOOL recycle)
{
    WCHAR target[MAX_PATH + 64], message[1024];
    if (n == 1)
        swprintf(target, ARRAYSIZE(target), L"「%ls」", paths);
    else
        swprintf(target, ARRAYSIZE(target), L"「%ls」で選択した %d 件", current, n);
    swprintf(message, ARRAYSIZE(message), recycle
        ? L"%lsをごみ箱に移動しますか？"
        : L"%lsを完全に削除しますか？\n\nごみ箱には移動しません。この操作は元に戻せません。", target);
    return MessageBoxW(window, message, recycle ? L"ごみ箱に移動" : L"完全に削除",
                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

typedef struct {
    HWND pane;
    HTREEITEM node;
    int row;
    const WCHAR *path;  // Only a context menu has a hit-tested path.
    const WCHAR *destination;
} CommandTarget;

static BOOL canTransferFolder(const CommandTarget *target)
{
    return target->pane == tree && target->path && target->path[0] &&
           treeIsRegularFolder(target->node);
}

static void refreshAfterPaste(const CommandTarget *target, BOOL fromTree)
{
    BOOL reload = !fromTree || !_wcsicmp(target->destination, current);
    if (fromTree && transferCut) {
        WCHAR parent[MAX_PATH];
        wcscpy(parent, transferFolder);
        PathRemoveFileSpecW(parent);
        // The open directory itself (or an ancestor) may have moved.
        if (PathIsPrefixW(transferFolder, current) &&
            GetFileAttributesW(transferFolder) == INVALID_FILE_ATTRIBUTES) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                if (!openNode(findFolderNode(parent))) openNode(treeComputer());
            }
        }
        if (!_wcsicmp(parent, current)) reload = TRUE;
        else refreshTreeFolder(NULL, parent, currentNode);
    }
    if (_wcsicmp(target->destination, current))
        refreshTreeFolder(target->node, target->destination, currentNode);
    if (reload && currentNode && current[0]) navigate(currentNode, AFTER_PASTE);
}

static BOOL isCancelled(HRESULT hr)
{
    return hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || hr == E_ABORT ||
           hr == COPYENGINE_E_USER_CANCELLED || hr == COPYENGINE_E_CANCELLED;
}

static void invokeRecycleSelection(const char *verb)
{
    if (currentNode != treeRecycleBin()) return;
    void **pidls = NULL;
    int n = listSelectedPidls(&pidls);
    if (n < 0) { report(RECYCLE_BIN_LABEL, ERROR_OUTOFMEMORY); return; }
    if (!n) return;
    HRESULT hr = invokeRecycleVerb(window, pidls, n, verb);
    free(pidls);
    if (FAILED(hr) && !isCancelled(hr))
        report(L"ファイル操作に失敗しました。", (DWORD)hr);
    if (strcmp(verb, "properties")) {
        treeUpdateRecycleIcon();
        if (currentNode == treeRecycleBin()) navigate(currentNode, RELOAD_FOLDER);
    }
}

static void emptyRecycle(void)
{
    HRESULT hr = emptyRecycleBin(window);
    if (FAILED(hr) && !isCancelled(hr))
        report(RECYCLE_BIN_LABEL, (DWORD)hr);
    treeUpdateRecycleIcon();
    if (currentNode == treeRecycleBin()) navigate(currentNode, RELOAD_FOLDER);
}

static void editFiles(UINT command, const CommandTarget *target)
{
    if (command == CMD_DELETE && currentNode == treeRecycleBin() && target->pane == list) {
        invokeRecycleSelection("delete");
        return;
    }
    // Capture Shift before confirmation so the prompt and operation always agree.
    const BOOL recycle = !(GetKeyState(VK_SHIFT) & 0x8000);
    HRESULT hr;
    if (command == FILE_PASTE) {
        if (!canPaste(target->destination)) return;
        BOOL fromTree = hasTreeTransfer();
        hr = pasteFiles(window, target->destination);
        refreshAfterPaste(target, fromTree);
    } else if (target->pane == tree) {
        if ((command != FILE_COPY && command != FILE_CUT) || !canTransferFolder(target)) return;
        WCHAR paths[MAX_PATH + 1] = {0};
        wcscpy(paths, target->path);
        hr = putFiles(window, paths, wcslen(paths) + 2, command == FILE_CUT);
        if (SUCCEEDED(hr)) {
            wcscpy(transferFolder, paths);
            transferSequence = GetClipboardSequenceNumber();
            transferCut = command == FILE_CUT;
        }
    } else {
        if (!current[0]) return;
        int n = ListView_GetSelectedCount(list);
        if (!n || GetFocus() != list) return;
        size_t capacity = (size_t)n * MAX_PATH + 1;
        WCHAR *paths = calloc(capacity, sizeof(WCHAR));
        if (!paths) { report(current, ERROR_OUTOFMEMORY); return; }
        size_t chars = selectedPaths(paths, capacity, current, n, nextSelected);
        if (!chars) {
            free(paths);
            report(current, ERROR_FILENAME_EXCED_RANGE);
            return;
        }
        if (command == FILE_COPY || command == FILE_CUT) {
            hr = putFiles(window, paths, chars, command == FILE_CUT);
        } else if (command == CMD_DELETE && confirmDelete(paths, n, recycle)) {
            hr = deleteFiles(window, paths, recycle);
        } else {
            free(paths);
            return;
        }
        free(paths);
    }
    if (FAILED(hr) && !isCancelled(hr))
        report(L"ファイル操作に失敗しました。", (DWORD)hr);
    if (command == CMD_DELETE) {
        treeUpdateRecycleIcon();
        SendMessageW(window, WM_COMMAND, REFRESH, 0);
    }
}

static BOOL dragActive;

void dragSelection(POINT origin, BOOL rightButton)
{
    if (dragActive || !current[0]) return;
    int n = ListView_GetSelectedCount(list);
    if (!n) return;
    size_t capacity = (size_t)n * MAX_PATH + 1;
    WCHAR *paths = calloc(capacity, sizeof(WCHAR));
    if (!paths) { report(current, ERROR_OUTOFMEMORY); return; }
    size_t chars = selectedPaths(paths, capacity, current, n, nextSelected);
    if (!chars) {
        free(paths);
        report(current, ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    WCHAR folder[MAX_PATH];
    wcscpy(folder, current);
    BOOL moved = FALSE;
    dragActive = TRUE;
    HRESULT hr = dragFiles(window, list, origin, folder, paths, n, rightButton, &moved);
    dragActive = FALSE;
    free(paths);
    if (FAILED(hr) && !isCancelled(hr))
        report(L"ファイル操作に失敗しました。", (DWORD)hr);
    if (moved) {
        treeUpdateRecycleIcon();
        if (currentNode && !wcscmp(current, folder))
            navigate(currentNode, RELOAD_FOLDER);
    }
}

void dragTreeNode(HTREEITEM node, POINT origin, BOOL rightButton)
{
    if (dragActive || !treeIsRegularFolder(node)) return;
    WCHAR path[MAX_PATH + 1] = {0}, parent[MAX_PATH];
    if (!nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return; }
    wcscpy(parent, path);
    PathRemoveFileSpecW(parent);
    BOOL moved = FALSE;
    dragActive = TRUE;
    HRESULT hr = dragFiles(window, tree, origin, parent, path, 1, rightButton, &moved);
    dragActive = FALSE;
    if (FAILED(hr) && !isCancelled(hr))
        report(L"ファイル操作に失敗しました。", (DWORD)hr);
    if (!moved) return;
    treeUpdateRecycleIcon();
    if (current[0] && PathIsPrefixW(path, current) &&
        GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            if (!openNode(findFolderNode(parent))) openNode(treeComputer());
        }
    }
    if (currentNode && current[0] && !_wcsicmp(parent, current))
        navigate(currentNode, RELOAD_FOLDER);
    else
        refreshTreeFolder(NULL, parent, currentNode);
}

static void createItem(BOOL folder)
{
    if (!currentNode || !current[0]) return;
    WCHAR path[MAX_PATH];
    DWORD error = createNewItem(current, folder, path);
    if (error) {
        report(current, error);
        return;
    }
    if (navigate(currentNode, RELOAD_FOLDER) && listSelectName(PathFindFileNameW(path)))
        listBeginRename();
}

#define WM_RESELECT_RENAMED (WM_APP + 2)
static WCHAR renamedFolder[MAX_PATH], renamedName[MAX_PATH];

static BOOL canRename(HWND pane, HTREEITEM node)
{
    return pane == tree ? treeIsRegularFolder(node) : pane == list && listCanRename();
}

BOOL renameItem(const WCHAR *base, const WCHAR *oldName, const WCHAR *name)
{
    if (!name || !wcscmp(oldName, name)) return FALSE;
    if (!validItemName(name)) {
        report(name, ERROR_INVALID_NAME);
        return FALSE;
    }
    WCHAR from[MAX_PATH], to[MAX_PATH];
    if (!joinPath(from, base, oldName) || !joinPath(to, base, name)) {
        report(name, ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    // MoveFileW never replaces an existing destination.
    if (!MoveFileW(from, to)) {
        report(to, GetLastError());
        return FALSE;
    }
    historyRename(&history, from, to);
    return TRUE;
}

void treeRenamed(HTREEITEM node, const WCHAR *base, const WCHAR *name)
{
    if (node == currentNode) {
        joinPath(current, base, name);
        updateTitle(name);
        updateStatus();
    } else if (!wcscmp(base, current)) {
        // Rebuild the visible listing only after the tree editor has closed.
        PostMessageW(window, WM_COMMAND, REFRESH, 0);
    } else if (currentNode) {
        // Renaming an ancestor also changes the active directory's path.
        for (HTREEITEM p = TreeView_GetParent(tree, currentNode); p; p = TreeView_GetParent(tree, p)) {
            if (p != node) continue;
            PostMessageW(window, WM_COMMAND, REFRESH, 0);
            break;
        }
    }
}

void listRenamed(const WCHAR *name)
{
    // Rebuild the virtual list only after the label editor has closed.
    wcscpy(renamedFolder, current);
    wcscpy(renamedName, name);
    PostMessageW(window, WM_RESELECT_RENAMED, 0, 0);
}

static void reselectRenamed(void)
{
    if (!currentNode || wcscmp(current, renamedFolder) || !navigate(currentNode, RELOAD_FOLDER)) return;
    listSelectName(renamedName);
}

static void executeCommand(UINT command, const CommandTarget *target);

static MenuState menuState(const CommandTarget *target)
{
    BOOL listSelection = target->pane == list &&
        (target->path ? target->row >= 0 : ListView_GetSelectedCount(list) != 0);
    BOOL recycle = currentNode == treeRecycleBin();
    return (MenuState){
        .viewMode = listViewMode(),
        .canBack = historyCanMove(&history, -1),
        .canForward = historyCanMove(&history, 1),
        .canGoUp = currentNode && TreeView_GetParent(tree, currentNode),
        .canOpen = target->node || listSelection,
        .canCreate = current[0] != 0,
        .canEdit = current[0] && listSelection,
        .canDelete = (current[0] || recycle) && listSelection,
        .canRename = canRename(target->pane, target->node),
        .canPaste = canPaste(target->destination)
    };
}

static CommandTarget focusedTarget(void)
{
    HWND pane = GetFocus();
    return (CommandTarget){
        .pane = pane,
        .node = pane == tree ? TreeView_GetSelection(tree) : NULL,
        .row = -1,
        .destination = current
    };
}

static void contextMenu(HWND pane, POINT screen)
{
    BOOL keyboard = screen.x == -1 && screen.y == -1;
    POINT p = screen;
    ScreenToClient(pane, &p);
    HTREEITEM node = NULL;
    int row = -1;
    RECT rect = {0};
    WCHAR path[MAX_PATH] = {0};
    SetFocus(pane);

    if (pane == tree) node = treeContextNode(p, keyboard, &rect);
    else row = listContextRow(p, keyboard, &rect);
    const Entry *entry = listEntry(row);
    if (keyboard) {
        screen = (POINT){ max(0, rect.left) + px(12), rect.bottom ? rect.bottom : px(32) };
        ClientToScreen(pane, &screen);
    }
    BOOL inRecycle = pane == list && currentNode == treeRecycleBin();
    if (node && (node == treeComputer() || node == treeControlPanel() || node == treeRecycleBin())) {
        path[0] = 0;
    } else if (node) {
        if (!nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return; }
    } else if (inRecycle) {
        path[0] = 0;
    } else if (row >= 0) {
        if (!entry || !joinPath(path, current, entry->name)) {
            report(current, ERROR_FILENAME_EXCED_RANGE);
            return;
        }
    } else {
        wcscpy(path, current);
    }

    // Use the same target for menu visibility, availability and execution.
    const WCHAR *destination = NULL;
    if (path[0]) {
        if (node || (entry && entry->folder)) destination = path;
        else if (pane == list && row < 0) destination = current;
    }

    CommandTarget target = { pane, node, row, path, destination };
    MenuState state = menuState(&target);
    PopupContext popup = {
        .expanded = node && TreeView_GetItemState(tree, node, TVIS_EXPANDED),
        .hasPath = path[0] != 0,
        .canTransfer = canTransferFolder(&target),
        .showPaste = destination != NULL
    };
    if (pane == tree) {
        popup.target = !node ? MENU_TREE_BACKGROUND
                     : node == treeControlPanel() ? MENU_TREE_ACTION
                     : node == treeRecycleBin() ? MENU_RECYCLE_TREE : MENU_TREE_ITEM;
    } else if (inRecycle) {
        popup.target = row < 0 ? MENU_RECYCLE_BACKGROUND : MENU_RECYCLE_ITEM;
    } else if (row < 0) {
        popup.target = MENU_LIST_BACKGROUND;
    } else {
        popup.target = entry->folder ? MENU_FOLDER : MENU_FILE;
    }
    if (popup.target == MENU_RECYCLE_TREE || popup.target == MENU_RECYCLE_BACKGROUND)
        popup.canEmptyRecycle = recycleBinHasItems();

    if (node) TreeView_SelectDropTarget(tree, node);
    UINT command = showContextMenu(window, screen, &state, &popup);
    if (node) TreeView_SelectDropTarget(tree, NULL);
    if (command) executeCommand(command, &target);
}

static LRESULT notify(NMHDR *hdr)
{
    if (hdr->code == NM_RCLICK && (hdr->hwndFrom == tree || hdr->hwndFrom == list)) {
        DWORD pos = GetMessagePos();
        contextMenu(hdr->hwndFrom, (POINT){ GET_X_LPARAM(pos), GET_Y_LPARAM(pos) });
        return TRUE; // Suppress the control's default WM_CONTEXTMENU.
    }
    if (hdr->hwndFrom == tree) return treeNotify(hdr);
    if (hdr->hwndFrom == list) return listNotify(hdr);
    return 0;
}

static void layout(void)
{
    RECT rc, bar;
    GetClientRect(window, &rc);
    SendMessageW(status, WM_SIZE, 0, 0);
    GetWindowRect(status, &bar);
    int height = max(0, rc.bottom - (bar.bottom - bar.top));
    int parts[] = { max(px(72), rc.right - px(430)), -1 };
    SendMessageW(status, SB_SETPARTS, 2, (LPARAM)parts);
    split = max(px(130), min(split, rc.right - px(260)));
    int left = split + px(5);
    MoveWindow(tree, 0, 0, split, height, TRUE);
    MoveWindow(list, left, 0, max(0, rc.right - left), height, TRUE);
}

static bool visitHistory(const WCHAR *path)
{
    if (!wcscmp(path, RECYCLE_BIN_TARGET)) return openNode(treeRecycleBin());
    // The virtual computer view is represented by an empty path.
    if (*path) {
        DWORD attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return false;
    }
    HTREEITEM node = *path ? findFolderNode(path) : treeComputer();
    return openNode(node);
}

static HTREEITEM requestedNode(void)
{
    int argc;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return NULL;
    HTREEITEM node = NULL;
    if (argc == 2 && !wcscmp(argv[1], L"--computer")) node = treeComputer();
    if (argc == 2 && !wcscmp(argv[1], L"--recycle")) node = treeRecycleBin();
    if (argc == 3 && !wcscmp(argv[1], L"--folder")) {
        WCHAR path[MAX_PATH];
        DWORD len = GetFullPathNameW(argv[2], MAX_PATH, path, NULL);
        if (len && len < MAX_PATH) node = findFolderNode(path);
        if (!node) report(argv[2], ERROR_PATH_NOT_FOUND);
    }
    LocalFree(argv);
    return node;
}

static BOOL resolveDrop(HWND target, POINT clientPt, WCHAR *destPath, void *context)
{
    (void)context;
    if (target == tree) return treeDropDestination(clientPt, destPath);
    if (currentNode == treeRecycleBin()) {
        wcscpy(destPath, RECYCLE_BIN_TARGET);
        return TRUE;
    }
    return listDropDestination(clientPt, destPath);
}

static void highlightDrop(HWND target, POINT clientPt, BOOL active, void *context)
{
    (void)context;
    if (target == tree) treeUpdateDropTarget(clientPt, active);
    else listUpdateDropTarget(clientPt, active && currentNode != treeRecycleBin());
}

static void completeDrop(HWND target, const WCHAR *destPath, BOOL moved, HRESULT hr, void *context)
{
    (void)target;
    (void)moved;
    (void)context;
    if (FAILED(hr)) {
        if (!isCancelled(hr))
            report(L"ファイル操作に失敗しました。", (DWORD)hr);
        return;
    }
    if (!wcscmp(destPath, RECYCLE_BIN_TARGET)) {
        treeUpdateRecycleIcon();
        if (currentNode == treeRecycleBin()) navigate(currentNode, RELOAD_FOLDER);
    } else if (!_wcsicmp(destPath, current)) {
        if (currentNode && current[0]) navigate(currentNode, AFTER_PASTE);
    } else {
        refreshTreeFolder(NULL, destPath, currentNode);
    }
}

static BOOL createControls(HINSTANCE instance)
{
    SHFILEINFOW info = {0};
    HIMAGELIST images = (HIMAGELIST)SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY,
        &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    folderIcon = info.iIcon;
    Settings settings;
    loadSettings(&settings);
    tree = createTree(window, instance, images, folderIcon);
    list = createList(window, instance, images, settings.detailColumns);
    DWORD style = WS_VISIBLE | WS_CHILD;
    status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, style | SBARS_SIZEGRIP,
        0,0,0,0, window, (HMENU)3, instance, NULL);
    if (!tree || !list || !status) return FALSE;
    DropHandler drop = { resolveDrop, highlightDrop, completeDrop, NULL };
    registerDropTarget(tree, window, &drop);
    registerDropTarget(list, window, &drop);
    layout();
    HTREEITEM start = loadTreeRoots();
    HTREEITEM requested = requestedNode();
    if (!openNode(requested) && !openNode(start)) openNode(treeComputer());
    return TRUE;
}

static void executeCommand(UINT command, const CommandTarget *target)
{
    switch (command) {
    case NEW_FOLDER: case NEW_FILE:
        createItem(command == NEW_FOLDER);
        break;
    case CMD_VIEW_DETAILS: case CMD_VIEW_ICONS: case CMD_VIEW_LIST:
        changeView(command);
        break;
    case FILE_CUT: case FILE_COPY: case FILE_PASTE: case CMD_DELETE:
        editFiles(command, target);
        break;
    case RENAME_ITEM:
        if (target->pane == tree) treeBeginRename(target->node);
        else if (target->pane == list) listBeginRename();
        break;
    case OPEN:
    case OPEN_NEW: {
        BOOL separate = command == OPEN_NEW || (GetKeyState(VK_CONTROL) & 0x8000);
        if (target->pane == tree) {
            if (separate) launchTreeNode(target->node);
            else openNode(target->node);
        } else openSelection(target->row, separate);
        break;
    }
    case TOGGLE: TreeView_Expand(tree, target->node, TVE_TOGGLE); break;
    case COPY_PATH:
        if (target->path && target->path[0]) copyPath(target->path);
        break;
    case RESTORE_ITEM:
        invokeRecycleSelection("undelete");
        break;
    case EMPTY_RECYCLE_BIN:
        emptyRecycle();
        break;
    case PROPERTIES: {
        if (currentNode == treeRecycleBin() && target->pane == list) {
            const Entry *entry = listEntry(target->row);
            if (entry && entry->pidl) invokeRecycleVerb(window, &entry->pidl, 1, "properties");
            break;
        }
        if (!target->path || !target->path[0]) break;
        SHELLEXECUTEINFOW info = { .cbSize = sizeof info, .hwnd = window,
            .fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI,
            .lpVerb = L"properties", .lpFile = target->path, .nShow = SW_SHOWNORMAL };
        if (!ShellExecuteExW(&info)) report(target->path, GetLastError());
        break;
    }
    case HISTORY_BACK: case HISTORY_FORWARD:
        historyMove(&history, command == HISTORY_BACK ? -1 : 1, visitHistory);
        break;
    case UP:
        if (currentNode) openNode(TreeView_GetParent(tree, currentNode));
        break;
    case REFRESH: if (currentNode) navigate(currentNode, RELOAD_FOLDER); break;
    case FOCUS_TREE: SetFocus(tree); break;
    case FOCUS_LIST: SetFocus(list); break;
    case QUIT: DestroyWindow(window); break;
    }
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        window = hwnd;
        return createControls(((CREATESTRUCTW *)lp)->hInstance) ? 0 : -1;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize = (POINT){px(520), px(300)};
        return 0;
    case WM_SIZE:
        if (status && wp != SIZE_MINIMIZED) layout();
        return 0;
    case WM_SETFOCUS:
        SetFocus(previousFocus == list ? list : tree);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) previousFocus = GetFocus();
        break;
    case WM_SETCURSOR:
        if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        dragging = TRUE;
        SetCapture(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) { split = GET_X_LPARAM(lp); layout(); }
        return 0;
    case WM_LBUTTONUP:
        if (dragging) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        dragging = FALSE;
        return 0;
    case WM_CONTEXTMENU:
        if ((HWND)wp == tree || (HWND)wp == list) {
            contextMenu((HWND)wp, (POINT){ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
            return 0;
        }
        break;
    case WM_RESELECT_RENAMED:
        reselectRenamed();
        return 0;
    case WM_UPDATE_SELECTION:
        selectionUpdatePending = FALSE;
        updateStatus();
        return 0;
    case WM_SAVE_COLUMNS:
        columnsSavePending = FALSE;
        listSyncDetailColumns(TRUE);
        return 0;
    case WM_NOTIFY:
        return notify((NMHDR *)lp);
    case WM_INITMENU: {
        if ((HMENU)wp != GetMenu(hwnd)) break;
        CommandTarget target = focusedTarget();
        MenuState state = menuState(&target);
        updateMenuBar((HMENU)wp, &state);
        return 0;
    }
    case WM_COMMAND: {
        CommandTarget target = focusedTarget();
        executeCommand(LOWORD(wp), &target);
        return 0;
    }
    case WM_DESTROY:
        listSyncDetailColumns(TRUE);
        revokeDropTarget(tree);
        revokeDropTarget(list);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev;
    (void)cmd;
    HRESULT com = OleInitialize(NULL);
    if (FAILED(com)) { report(L"OLE", (DWORD)com); return 1; }
    INITCOMMONCONTROLSEX controls = { sizeof controls, ICC_WIN95_CLASSES };
    InitCommonControlsEx(&controls);
    HDC dc = GetDC(NULL);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    split = px(255);
    WNDCLASSEXW cls = { .cbSize = sizeof cls, .lpfnWndProc = proc, .hInstance = instance, .lpszClassName = L"FilerWindow",
        .hCursor = LoadCursorW(NULL, IDC_ARROW), 
        .hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_FILER)),
        .hIconSm = LoadImageW(instance, MAKEINTRESOURCEW(IDI_FILER), IMAGE_ICON,
                              GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED),
        .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1) };
    if (!RegisterClassExW(&cls)) return 1;
    HWND mainWindow = CreateWindowW(cls.lpszClassName, L"filer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, px(1020), px(660), NULL, createMenuBar(), instance, NULL);
    if (!mainWindow) return 1;
    ShowWindow(mainWindow, show);
    UpdateWindow(mainWindow);
    HACCEL accel = createAccelerators();
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.hwnd == list && (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK)
            && handleListClick(&msg)) continue;
        if (msg.hwnd == tree && (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK)
            && (msg.wParam & MK_CONTROL)) {
            HTREEITEM node = treeItemAt((POINT){ GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam) });
            if (node) {
                if (msg.message == WM_LBUTTONDOWN) launchTreeNode(node);
                continue;
            }
        }
        // Leave Ctrl+C/X/V and Delete to the inline text editor.
        BOOL paneKey = msg.hwnd == tree || msg.hwnd == list || msg.hwnd == mainWindow;
        if (paneKey && TranslateAcceleratorW(mainWindow, accel, &msg)) continue;
        if (msg.hwnd == tree && msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            openNode(TreeView_GetSelection(tree));
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB) {
            SetFocus(GetFocus() == tree ? list : tree);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyAcceleratorTable(accel);
    freeList();
    freeEntries(entries, count);
    OleUninitialize();
    return 0;
}
