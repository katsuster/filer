#define _UNICODE
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdint.h>
#include <wctype.h>
#include <stdlib.h>
#include <limits.h>
#include "resource.h"
#include "menu.h"
#include "fileops.h"
#include "selection.h"
#include "history.h"

_Static_assert(MAX_PATH == PATH_CAPACITY, "Path buffer sizes must match");

static UINT viewMode = CMD_VIEW_DETAILS;
typedef struct {
    WCHAR name[MAX_PATH];
    FILETIME modified;
    ULONGLONG size;
    BOOL folder;
    int icon;
} Entry;

static HWND window, tree, list, status;
static HWND previousFocus;
// The tree uses the original name order. Only the file view reorders rows.
typedef struct {
    Entry *entry;
    const WCHAR *type;
    UINT state;
} Row;
enum { COL_NAME, COL_MODIFIED, COL_TYPE, COL_SIZE, COL_COUNT };
static int sortColumn = COL_NAME;
static BOOL descending;
static Entry *entries;
static Row *rows;
static int count, folders, folderIcon, split, dpi;
static WCHAR current[MAX_PATH];
static History history;
static HTREEITEM desktopNode, computerNode;
// The keyboard cursor may move independently of the directory shown in the list.
static HTREEITEM currentNode;
static WCHAR computerLabel[] = L"マイコンピュータ";
static WCHAR desktopPath[MAX_PATH];
static BOOL dragging;

static int px(int v) { return MulDiv(v, dpi, 96); }

static void report(const WCHAR *path, DWORD code)
{
    WCHAR reason[512] = L"", msg[1024];
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, code, 0, reason, ARRAYSIZE(reason), NULL);
    swprintf(msg, ARRAYSIZE(msg), L"%ls\n\n%ls (%lu)", path, reason, code);
    MessageBoxW(window, msg, L"filer", MB_OK | MB_ICONWARNING);
}

static int compare(const void *a, const void *b)
{
    const Entry *x = a, *y = b;
    if (x->folder != y->folder) return y->folder - x->folder;
    return StrCmpLogicalW(x->name, y->name);
}

/* Commit a new listing only after enumeration succeeds. */
static DWORD scan(const WCHAR *path, BOOL dirsOnly, Entry **result, int *length)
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

static void nodeName(HTREEITEM node, WCHAR *name)
{
    TVITEMW item = { .mask = TVIF_TEXT, .hItem = node,
                     .pszText = name, .cchTextMax = MAX_PATH };
    name[0] = 0;
    TreeView_GetItem(tree, &item);
}

static BOOL nodePath(HTREEITEM node, WCHAR *path)
{
    if (!node || node == computerNode) return FALSE;
    if (node == desktopNode) {
        wcscpy(path, desktopPath);
        return TRUE;
    }
    WCHAR name[MAX_PATH], base[MAX_PATH];
    HTREEITEM parent = TreeView_GetParent(tree, node);
    nodeName(node, name);
    if (parent == computerNode) { wcscpy(path, name); return TRUE; }
    return nodePath(parent, base) && joinPath(path, base, name);
}

static HTREEITEM addNode(HTREEITEM parent, WCHAR *name, int icon)
{
    TVINSERTSTRUCTW ins = { .hParent = parent, .hInsertAfter = TVI_FIRST };
    ins.item.mask = TVIF_TEXT | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    ins.item.pszText = name;
    ins.item.cChildren = 1;
    ins.item.iImage = ins.item.iSelectedImage = icon;
    return TreeView_InsertItem(tree, &ins);
}

static void populate(HTREEITEM node, Entry *items, int n)
{
    HTREEITEM child;
    while ((child = TreeView_GetChild(tree, node))) TreeView_DeleteItem(tree, child);
    int hasChildren = 0;
    for (int i = n - 1; i >= 0; --i) {
        if (!items[i].folder) continue;
        addNode(node, items[i].name, items[i].icon);
        hasChildren = 1;
    }
    TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = node, .cChildren = hasChildren };
    TreeView_SetItem(tree, &item);
}

static BOOL expandNode(HTREEITEM node)
{
    if (node == computerNode || TreeView_GetChild(tree, node)) return TRUE;
    WCHAR path[MAX_PATH];
    if (!nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return FALSE; }
    Entry *items;
    int n;
    DWORD err = scan(path, TRUE, &items, &n);
    if (err) { report(path, err); return FALSE; }
    populate(node, items, n);
    free(items);
    return n > 0;
}

#define WM_UPDATE_SELECTION (WM_APP + 1)
static BOOL selectionUpdatePending;

static bool nextSelected(int *row, SelectedItem *item)
{
    *row = ListView_GetNextItem(list, *row, LVNI_SELECTED);
    if (*row < 0 || *row >= count) return false;
    const Entry *e = rows[*row].entry;
    *item = (SelectedItem){ e->name, e->size, e->folder };
    return true;
}

static void updateStatus(void)
{
    WCHAR summary[128], size[64];
    unsigned selected = ListView_GetSelectedCount(list);
    if (current[0]) {
        StrFormatByteSizeW(selectedBytes(nextSelected), size, ARRAYSIZE(size));
        swprintf(summary, ARRAYSIZE(summary), L"  フォルダー %d    ファイル %d    選択 %u 件    合計 %ls",
                 folders, count - folders, selected, size);
    } else {
        swprintf(summary, ARRAYSIZE(summary), L"  ドライブ %d    選択 %u 件", count, selected);
    }
    SendMessageW(status, SB_SETTEXTW, 0, (LPARAM)(current[0] ? current : computerLabel));
    SendMessageW(status, SB_SETTEXTW, 1, (LPARAM)summary);
}

static DWORD scanDrives(Entry **items, int *n)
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

static int *clickRows;
static int clickRow, clickCount;

static void clearClickSelection(void)
{
    free(clickRows);
    clickRows = NULL;
}

/* Share shell type labels across files with the same extension in this directory. */
typedef struct FileType {
    struct FileType *next;
    WCHAR label[80];
    WCHAR extension[];
} FileType;
static FileType *typeCache[127];

static void clearTypes(void)
{
    for (size_t i = 0; i < ARRAYSIZE(typeCache); ++i) {
        FileType *type = typeCache[i];
        while (type) {
            FileType *next = type->next;
            free(type);
            type = next;
        }
        typeCache[i] = NULL;
    }
}

static const WCHAR *fileType(const Entry *entry)
{
    if (entry->folder) return entry->name[1] == L':' ? L"ドライブ" : L"フォルダー";
    const WCHAR *ext = PathFindExtensionW(entry->name);
    if (!*ext) return L"ファイル";
    unsigned hash = 0;
    for (const WCHAR *p = ext; *p; ++p) hash = 31 * hash + towlower(*p);
    FileType **bucket = &typeCache[hash % ARRAYSIZE(typeCache)];
    for (FileType *type = *bucket; type; type = type->next)
        if (!_wcsicmp(type->extension, ext)) return type->label;

    FileType *type = malloc(sizeof *type + (wcslen(ext) + 1) * sizeof(WCHAR));
    if (!type) return L"ファイル";
    wcscpy(type->extension, ext);
    SHFILEINFOW info = {0};
    SHGetFileInfoW(entry->name, FILE_ATTRIBUTE_NORMAL, &info, sizeof info,
                   SHGFI_USEFILEATTRIBUTES | SHGFI_TYPENAME);
    if (info.szTypeName[0])
        wcscpy(type->label, info.szTypeName);
    else
        swprintf(type->label, ARRAYSIZE(type->label), L"%.70ls ファイル", ext + 1);
    type->next = *bucket;
    *bucket = type;
    return type->label;
}

static int compareRows(const void *a, const void *b)
{
    const Row *left = a, *right = b;
    const Entry *x = left->entry, *y = right->entry;
    if (x->folder != y->folder) return y->folder - x->folder;

    int order = 0;
    if (sortColumn == COL_MODIFIED)
        order = CompareFileTime(&x->modified, &y->modified);
    else if (sortColumn == COL_TYPE && left->type != right->type)
        order = StrCmpLogicalW(left->type, right->type);
    else if (sortColumn == COL_SIZE && !x->folder)
        order = (x->size > y->size) - (x->size < y->size);

    // Both pointers refer to the same array, already in natural name order.
    if (!order) order = (x > y) - (x < y);
    return descending ? -order : order;
}

static void orderRows(void)
{
    if (sortColumn == COL_TYPE) {
        for (int i = 0; i < count; ++i)
            if (!rows[i].type) rows[i].type = fileType(rows[i].entry);
    }
    qsort(rows, count, sizeof *rows, compareRows);
}

static void updateSortArrow(void)
{
    HWND header = ListView_GetHeader(list);
    for (int i = 0; i < COL_COUNT; ++i) {
        HDITEMW item = { .mask = HDI_FORMAT };
        if (!Header_GetItem(header, i, &item)) continue;
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == sortColumn) item.fmt |= descending ? HDF_SORTDOWN : HDF_SORTUP;
        Header_SetItem(header, i, &item);
    }
}

static void sortByColumn(int column)
{
    if (column < 0 || column >= COL_COUNT) return;
    descending = column == sortColumn && !descending;
    sortColumn = column;
    clearClickSelection();
    if (count > 1) {
        // The virtual list stores selection by index. Carry it along with each row.
        int focus = ListView_GetNextItem(list, -1, LVNI_FOCUSED);
        int mark = ListView_GetSelectionMark(list);
        Entry *anchor = mark >= 0 && mark < count ? rows[mark].entry : NULL;
        for (int i = 0; i < count; ++i) rows[i].state = i == focus ? LVIS_FOCUSED : 0;
        int row = -1;
        while ((row = ListView_GetNextItem(list, row, LVNI_SELECTED)) >= 0 && row < count)
            rows[row].state |= LVIS_SELECTED;

        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        orderRows();
        int visible = -1;
        for (int i = 0; i < count; ++i) {
            if (rows[i].entry == anchor) ListView_SetSelectionMark(list, i);
            if (!rows[i].state) continue;
            ListView_SetItemState(list, i, rows[i].state, LVIS_SELECTED | LVIS_FOCUSED);
            if (visible < 0 || (rows[i].state & LVIS_FOCUSED)) visible = i;
        }
        if (visible >= 0) ListView_EnsureVisible(list, visible, FALSE);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, NULL, TRUE);
    }
    updateSortArrow();
}

static void updateTitle(const WCHAR *name)
{
    WCHAR title[MAX_PATH + ARRAYSIZE(L" - filer")];
    swprintf(title, ARRAYSIZE(title), L"%ls - filer", name);
    SetWindowTextW(window, title);
}

static BOOL navigate(HTREEITEM node, BOOL refresh)
{
    // An empty current path denotes the virtual drive list.
    WCHAR path[MAX_PATH] = L"";
    BOOL computer = node == computerNode;
    if (!computer && !nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return FALSE; }
    Entry *items;
    int n;
    DWORD err = computer ? scanDrives(&items, &n) : scan(path, FALSE, &items, &n);
    if (err) { report(computer ? computerLabel : path, err); return FALSE; }
    Row *newRows = n ? calloc(n, sizeof *newRows) : NULL;
    if (n && !newRows) {
        free(items);
        report(computer ? computerLabel : path, ERROR_OUTOFMEMORY);
        return FALSE;
    }
    for (int i = 0; i < n; ++i) newRows[i].entry = &items[i];
    clearClickSelection();
    ListView_SetItemCount(list, 0);
    clearTypes();
    free(rows);
    rows = newRows;
    free(entries);
    entries = items;
    count = n;
    if (n > 1 && (sortColumn != COL_NAME || descending)) orderRows();
    folders = 0;
    while (folders < n && entries[folders].folder) ++folders;
    if (currentNode != node) {
        if (currentNode) TreeView_SetItemState(tree, currentNode, 0, TVIS_BOLD);
        currentNode = node;
        TreeView_SetItemState(tree, currentNode, TVIS_BOLD, TVIS_BOLD);
    }
    wcscpy(current, path);
    if (!refresh) historyRecord(&history, current);
    WCHAR name[MAX_PATH];
    nodeName(node, name);
    updateTitle(name);
    if (refresh) populate(node, entries, count);
    ListView_SetItemCount(list, count);
    if (count) ListView_EnsureVisible(list, 0, FALSE);
    updateStatus();
    return TRUE;
}

static BOOL openNode(HTREEITEM node)
{
    if (!node || (node != currentNode && !navigate(node, FALSE))) return FALSE;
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
    if (path) {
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
    if (node == computerNode) launchFiler(NULL);
    else if (nodePath(node, path)) launchFiler(path);
    else report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE);
}

static void openEntry(int index, bool separate)
{
    if (index < 0 || index >= count) return;
    Entry *e = rows[index].entry;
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
    HTREEITEM parent = currentNode;
    // A previously expanded branch may predate the current listing.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt) populate(parent, entries, count);
        for (HTREEITEM c = TreeView_GetChild(tree, parent); c; c = TreeView_GetNextSibling(tree, c)) {
            WCHAR name[MAX_PATH];
            nodeName(c, name);
            if (!wcscmp(name, e->name)) {
                TreeView_Expand(tree, parent, TVE_EXPAND);
                openNode(c);
                return;
            }
        }
    }
    report(path, ERROR_OUTOFMEMORY);
}

static bool confirmOpen(int n)
{
    WCHAR message[128];
    swprintf(message, ARRAYSIZE(message), L"選択した %d 件をすべて開きますか？", n);
    return MessageBoxW(window, message, L"複数の項目を開く",
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

static int *selectedRows(int n)
{
    int *indices = calloc(n, sizeof *indices);
    if (!indices) return NULL;
    int row = -1;
    for (int i = 0; i < n; ++i) {
        row = ListView_GetNextItem(list, row, LVNI_SELECTED);
        if (row < 0 || row >= count) {
            free(indices);
            return NULL;
        }
        indices[i] = row;
    }
    return indices;
}

static void openSelection(int index, bool separate)
{
    int n = ListView_GetSelectedCount(list);
    if (!n) {
        openEntry(index, separate);
        return;
    }
    int *indices = selectedRows(n);
    if (!indices) { report(current, ERROR_OUTOFMEMORY); return; }
    openRows(indices, n, separate, confirmOpen, openEntry);
    free(indices);
}

static void display(LVITEMW *item)
{
    if (item->iItem < 0 || item->iItem >= count) return;
    Entry *e = rows[item->iItem].entry;
    if (item->mask & LVIF_IMAGE) {
        if (e->icon < 0) {
            SHFILEINFOW info = {0};
            SHGetFileInfoW(e->name, FILE_ATTRIBUTE_NORMAL, &info, sizeof info,
                SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
            e->icon = info.iIcon;
        }
        item->iImage = e->icon;
    }
    if (!(item->mask & LVIF_TEXT)) return;
    WCHAR buf[80] = L"";
    const WCHAR *text = buf;
    switch (item->iSubItem) {
    case COL_NAME: text = e->name; break;
    case COL_MODIFIED: {
        if (!current[0]) break;
        FILETIME local;
        SYSTEMTIME t;
        if (FileTimeToLocalFileTime(&e->modified, &local) && FileTimeToSystemTime(&local, &t))
            swprintf(buf, ARRAYSIZE(buf), L"%04u/%02u/%02u %02u:%02u",
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        break;
    }
    case COL_TYPE:
        if (!rows[item->iItem].type) rows[item->iItem].type = fileType(e);
        text = rows[item->iItem].type;
        break;
    case COL_SIZE:
        if (!e->folder) StrFormatByteSizeW(e->size, buf, ARRAYSIZE(buf));
        break;
    }
    lstrcpynW(item->pszText, text, item->cchTextMax);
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

static BOOL canPaste(const WCHAR *destination)
{
    return destination && destination[0] && IsClipboardFormatAvailable(CF_HDROP);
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

static void editFiles(UINT command, const WCHAR *destination)
{
    // Capture Shift before confirmation so the prompt and operation always agree.
    const BOOL recycle = !(GetKeyState(VK_SHIFT) & 0x8000);
    HRESULT hr;
    if (command == FILE_PASTE) {
        if (!canPaste(destination)) return;
        hr = pasteFiles(window, destination);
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
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED) && hr != E_ABORT)
        report(L"ファイル操作に失敗しました。", (DWORD)hr);
    if (command != FILE_COPY && command != FILE_CUT)
        SendMessageW(window, WM_COMMAND, REFRESH, 0);
}

#define WM_RESELECT_RENAMED (WM_APP + 2)
static WCHAR renamedFolder[MAX_PATH], renamedName[MAX_PATH];

static BOOL canRename(HWND pane, HTREEITEM node)
{
    if (pane == tree) {
        HTREEITEM parent = node ? TreeView_GetParent(tree, node) : NULL;
        return parent && parent != computerNode;
    }
    return pane == list && current[0] && ListView_GetSelectedCount(list) == 1;
}

static void beginRename(HWND pane, HTREEITEM node)
{
    if (!canRename(pane, node)) return;
    SetFocus(pane);
    if (pane == tree) {
        TreeView_SelectItem(tree, node);
        if (TreeView_GetSelection(tree) == node) TreeView_EditLabel(tree, node);
    } else {
        int row = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (row < 0 || row >= count) return;
        ListView_EnsureVisible(list, row, FALSE);
        HWND edit = ListView_EditLabel(list, row);
        if (edit && !rows[row].entry->folder) {
            const WCHAR *name = rows[row].entry->name;
            const WCHAR *dot = wcsrchr(name, L'.');
            if (dot && dot != name) SendMessageW(edit, EM_SETSEL, 0, dot - name);
        }
    }
}

static BOOL renameItem(const WCHAR *base, const WCHAR *oldName, const WCHAR *name)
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

static BOOL finishTreeRename(const TVITEMW *item)
{
    HTREEITEM parent = TreeView_GetParent(tree, item->hItem);
    if (!parent || parent == computerNode || !item->pszText || item->hItem != TreeView_GetSelection(tree)) return FALSE;
    WCHAR base[MAX_PATH], oldName[MAX_PATH];
    nodeName(item->hItem, oldName);
    if (!nodePath(parent, base) || !renameItem(base, oldName, item->pszText)) return FALSE;
    if (item->hItem == currentNode) {
        joinPath(current, base, item->pszText);
        updateTitle(item->pszText);
        updateStatus();
    } else if (!wcscmp(base, current)) {
        // Rebuild the visible listing only after the tree editor has closed.
        PostMessageW(window, WM_COMMAND, REFRESH, 0);
    } else if (currentNode) {
        // Renaming an ancestor also changes the active directory's path.
        for (HTREEITEM p = TreeView_GetParent(tree, currentNode); p; p = TreeView_GetParent(tree, p)) {
            if (p != item->hItem) continue;
            PostMessageW(window, WM_COMMAND, REFRESH, 0);
            break;
        }
    }
    return TRUE;
}

static BOOL finishListRename(const LVITEMW *item)
{
    int row = item->iItem;
    if (!current[0] || row < 0 || row >= count || !item->pszText) return FALSE;
    if (!renameItem(current, rows[row].entry->name, item->pszText)) return FALSE;
    wcscpy(rows[row].entry->name, item->pszText);
    // Rebuild the virtual list only after the label editor has closed.
    wcscpy(renamedFolder, current);
    wcscpy(renamedName, item->pszText);
    PostMessageW(window, WM_RESELECT_RENAMED, 0, 0);
    return TRUE;
}

static void reselectRenamed(void)
{
    if (!currentNode || wcscmp(current, renamedFolder) || !navigate(currentNode, TRUE)) return;
    for (int i = 0; i < count; ++i) {
        if (wcscmp(rows[i].entry->name, renamedName)) continue;
        ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetSelectionMark(list, i);
        ListView_EnsureVisible(list, i, FALSE);
        break;
    }
}

static void changeView(UINT mode)
{
    if (mode == viewMode) return;
    int anchor = ListView_GetNextItem(list, -1, LVNI_FOCUSED);
    if (anchor < 0) anchor = ListView_GetNextItem(list, -1, LVNI_SELECTED);

    // Keep the virtual list, its selection and the report columns intact.
    LONG_PTR style = GetWindowLongPtrW(list, GWL_STYLE) & ~LVS_TYPEMASK;
    style |= mode == CMD_VIEW_ICONS ? LVS_ICON : mode == CMD_VIEW_LIST ? LVS_LIST : LVS_REPORT;
    SetWindowLongPtrW(list, GWL_STYLE, style);
    if (mode == CMD_VIEW_LIST) ListView_SetColumnWidth(list, 0, px(190));
    if (mode == CMD_VIEW_ICONS) ListView_SetIconSpacing(list, px(108), px(86));
    viewMode = mode;
    if (mode == CMD_VIEW_DETAILS) updateSortArrow();
    if (anchor >= 0) ListView_EnsureVisible(list, anchor, FALSE);
    InvalidateRect(list, NULL, TRUE);
}

static int listRowAt(POINT point)
{
    LVHITTESTINFO hit = { .pt = point };
    return viewMode == CMD_VIEW_DETAILS ? ListView_SubItemHitTest(list, &hit)
                                        : ListView_HitTest(list, &hit);
}

/* The first click can collapse a multi-selection before WM_LBUTTONDBLCLK. */
static BOOL handleListClick(const MSG *msg)
{
    int row = listRowAt((POINT){ GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam) });
    if (msg->message == WM_LBUTTONDOWN) {
        clearClickSelection();
        int n = ListView_GetSelectedCount(list);
        if (n > 1 && row >= 0 && ListView_GetItemState(list, row, LVIS_SELECTED)) {
            clickRows = selectedRows(n);
            clickCount = n;
            clickRow = row;
        }
        return FALSE;
    }
    BOOL separate = (msg->wParam & MK_CONTROL) != 0;
    if (clickRows && row == clickRow) {
        int *indices = clickRows;
        clickRows = NULL;
        openRows(indices, clickCount, separate, confirmOpen, openEntry);
        free(indices);
        return TRUE;
    }
    clearClickSelection();
    if (row >= 0 && row < count && separate) {
        openSelection(row, true);
        return TRUE;
    }
    return FALSE;
}

typedef struct {
    HWND pane;
    HTREEITEM node;
    int row;
    const WCHAR *path;  // Only a context menu has a hit-tested path.
    const WCHAR *destination;
} CommandTarget;

static void executeCommand(UINT command, const CommandTarget *target);

static MenuState menuState(const CommandTarget *target)
{
    BOOL listSelection = target->pane == list &&
        (target->path ? target->row >= 0 : ListView_GetSelectedCount(list) != 0);
    return (MenuState){
        .viewMode = viewMode,
        .canBack = historyCanMove(&history, -1),
        .canForward = historyCanMove(&history, 1),
        .canGoUp = currentNode && TreeView_GetParent(tree, currentNode),
        .canOpen = target->node || listSelection,
        .canEdit = current[0] && listSelection,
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

    if (pane == tree) {
        if (keyboard) {
            node = TreeView_GetSelection(tree);
            if (node) {
                TreeView_EnsureVisible(tree, node);
                TreeView_GetItemRect(tree, node, &rect, TRUE);
            }
        } else {
            TVHITTESTINFO hit = { .pt = p };
            TreeView_HitTest(tree, &hit);
            if (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT | TVHT_ONITEMBUTTON))
                node = hit.hItem;
        }
    } else if (keyboard) {
        row = ListView_GetNextItem(list, -1, LVNI_FOCUSED | LVNI_SELECTED);
        if (row < 0) row = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (row >= 0) {
            ListView_EnsureVisible(list, row, FALSE);
            ListView_GetItemRect(list, row, &rect, LVIR_BOUNDS);
        }
    } else {
        row = listRowAt(p);
        if (row >= 0 && !ListView_GetItemState(list, row, LVIS_SELECTED)) {
            ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
            ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }
    if (keyboard) {
        screen = (POINT){ max(0, rect.left) + px(12), rect.bottom ? rect.bottom : px(32) };
        ClientToScreen(pane, &screen);
    }
    if (node && node == computerNode) {
        path[0] = 0;
    } else if (node) {
        if (!nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return; }
    } else if (row >= 0) {
        if (row >= count || !joinPath(path, current, rows[row].entry->name)) {
            report(current, ERROR_FILENAME_EXCED_RANGE);
            return;
        }
    } else {
        wcscpy(path, current);
    }

    // Use the same target for menu visibility, availability and execution.
    const WCHAR *destination = NULL;
    if (path[0]) {
        if (node || (row >= 0 && rows[row].entry->folder)) destination = path;
        else if (pane == list && row < 0) destination = current;
    }

    CommandTarget target = { pane, node, row, path, destination };
    MenuState state = menuState(&target);
    PopupContext popup = {
        .expanded = node && TreeView_GetItemState(tree, node, TVIS_EXPANDED),
        .hasPath = path[0] != 0,
        .showPaste = destination != NULL
    };
    if (pane == tree)
        popup.target = node ? MENU_TREE_ITEM : MENU_TREE_BACKGROUND;
    else if (row < 0)
        popup.target = MENU_LIST_BACKGROUND;
    else
        popup.target = rows[row].entry->folder ? MENU_FOLDER : MENU_FILE;

    if (node) TreeView_SelectDropTarget(tree, node);
    UINT command = showContextMenu(window, screen, &state, &popup);
    if (node) TreeView_SelectDropTarget(tree, NULL);
    if (command) executeCommand(command, &target);
}

static const WCHAR *entryName(int row)
{
    return rows[row].entry->name;
}

static LRESULT notify(NMHDR *hdr)
{
    if (hdr->code == NM_RCLICK && (hdr->hwndFrom == tree || hdr->hwndFrom == list)) {
        DWORD pos = GetMessagePos();
        contextMenu(hdr->hwndFrom, (POINT){ GET_X_LPARAM(pos), GET_Y_LPARAM(pos) });
        return TRUE; // Suppress the control's default WM_CONTEXTMENU.
    }
    if (hdr->hwndFrom == tree) {
        if (hdr->code == TVN_BEGINLABELEDITW)
            return !canRename(tree, ((NMTVDISPINFOW *)hdr)->item.hItem);
        if (hdr->code == TVN_ENDLABELEDITW)
            return finishTreeRename(&((NMTVDISPINFOW *)hdr)->item);
        // NM_CLICK also fires on a row already highlighted by the keyboard.
        if (hdr->code == NM_CLICK) {
            DWORD pos = GetMessagePos();
            TVHITTESTINFO hit = { .pt = { GET_X_LPARAM(pos), GET_Y_LPARAM(pos) } };
            ScreenToClient(tree, &hit.pt);
            TreeView_HitTest(tree, &hit);
            if (hit.hItem && (hit.flags & TVHT_ONITEM)) openNode(hit.hItem);
            return 0;
        }
        NMTREEVIEWW *event = (NMTREEVIEWW *)hdr;
        if (hdr->code == TVN_ITEMEXPANDINGW && event->action == TVE_EXPAND)
            return !expandNode(event->itemNew.hItem);
    } else if (hdr->hwndFrom == list) {
        switch (hdr->code) {
        case LVN_COLUMNCLICK:
            sortByColumn(((NMLISTVIEW *)hdr)->iSubItem);
            break;
        case LVN_ODFINDITEMW: {
            // The list control handles the typing interval, focus and scrolling.
            const NMLVFINDITEMW *find = (const NMLVFINDITEMW *)hdr;
            if (!(find->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL))) return -1;
            return findPrefix(find->lvfi.psz, find->iStart, count, entryName);
        }
        case LVN_BEGINLABELEDITW:
            return !canRename(list, NULL);
        case LVN_ENDLABELEDITW:
            return finishListRename(&((NMLVDISPINFOW *)hdr)->item);
        case LVN_GETDISPINFOW:
            display(&((NMLVDISPINFOW *)hdr)->item);
            break;
        case LVN_ITEMCHANGED:
        case LVN_ODSTATECHANGED:
            // Coalesce notifications from a single multi-selection gesture.
            if (!selectionUpdatePending)
                selectionUpdatePending = PostMessageW(window, WM_UPDATE_SELECTION, 0, 0);
            break;
        case LVN_ITEMACTIVATE: {
            int index = ((NMITEMACTIVATE *)hdr)->iItem;
            openSelection(index, GetKeyState(VK_CONTROL) & 0x8000);
            break;
        }
        }
    }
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

/* Resolve the requested folder through the tree without selecting intermediate rows. */
static HTREEITEM findFolderNode(const WCHAR *path)
{
    HTREEITEM node = computerNode;
    const WCHAR *part = path;
    size_t desktopLen = wcslen(desktopPath);
    if (desktopNode && desktopLen && !_wcsnicmp(path, desktopPath, desktopLen) &&
        (!path[desktopLen] || path[desktopLen] == L'\\' || desktopPath[desktopLen - 1] == L'\\')) {
        node = desktopNode;
        part += desktopLen;
        if (*part == L'\\') ++part;
    }
    while (*part) {
        const WCHAR *end = wcschr(part, L'\\');
        size_t n = end ? (size_t)(end - part) : wcslen(part);
        if (node == computerNode && end) ++n; // Drive labels include the backslash.
        TreeView_Expand(tree, node, TVE_EXPAND);
        HTREEITEM match = NULL;
        for (HTREEITEM c = TreeView_GetChild(tree, node); c; c = TreeView_GetNextSibling(tree, c)) {
            WCHAR name[MAX_PATH];
            nodeName(c, name);
            if (wcslen(name) != n || _wcsnicmp(name, part, n)) continue;
            match = c;
            if (!wcsncmp(name, part, n)) break;
        }
        if (!match) return NULL;
        node = match;
        if (!end) break;
        part = end + 1;
    }
    return node;
}

static bool visitHistory(const WCHAR *path)
{
    // The virtual computer view is represented by an empty path.
    if (*path) {
        DWORD attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return false;
    }
    HTREEITEM node = *path ? findFolderNode(path) : computerNode;
    return openNode(node);
}

static HTREEITEM requestedNode(void)
{
    int argc;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return NULL;
    HTREEITEM node = NULL;
    if (argc == 2 && !wcscmp(argv[1], L"--computer")) node = computerNode;
    if (argc == 3 && !wcscmp(argv[1], L"--folder")) {
        WCHAR path[MAX_PATH];
        DWORD len = GetFullPathNameW(argv[2], MAX_PATH, path, NULL);
        if (len && len < MAX_PATH) node = findFolderNode(path);
        if (!node) report(argv[2], ERROR_PATH_NOT_FOUND);
    }
    LocalFree(argv);
    return node;
}

static void loadTreeRoots(void)
{
    WCHAR cwd[MAX_PATH];
    DWORD len = GetCurrentDirectoryW(MAX_PATH, cwd);
    if (!len || len >= MAX_PATH || cwd[1] != L':') wcscpy(cwd, L"C:\\");
    SHSTOCKICONINFO stock = { .cbSize = sizeof stock };
    int icon = folderIcon;
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DESKTOPPC, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &stock)))
        icon = stock.iSysImageIndex;
    computerNode = addNode(TVI_ROOT, computerLabel, icon);
    HTREEITEM start = NULL;
    Entry *drives;
    int n;
    if (computerNode && !scanDrives(&drives, &n)) {
        populate(computerNode, drives, n);
        free(drives);
        TreeView_Expand(tree, computerNode, TVE_EXPAND);
        for (HTREEITEM drive = TreeView_GetChild(tree, computerNode); drive;
             drive = TreeView_GetNextSibling(tree, drive)) {
            WCHAR root[MAX_PATH];
            nodeName(drive, root);
            if (!start || !_wcsnicmp(root, cwd, 3)) start = drive;
        }
    }
    // addNode inserts at the top. Keep the initial drive selection unchanged.
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT,
                         desktopPath) == S_OK && desktopPath[0]) {
        SHFILEINFOW info = {0};
        int icon = folderIcon;
        if (SHGetFileInfoW(desktopPath, 0, &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
            icon = info.iIcon;
        desktopNode = addNode(TVI_ROOT, L"デスクトップ", icon);
        if (!start) start = desktopNode;
    }
    if (!start) start = computerNode;
    HTREEITEM requested = requestedNode();
    if (!openNode(requested) && !openNode(start)) openNode(computerNode);
}

static BOOL createControls(HINSTANCE instance)
{
    DWORD style = WS_VISIBLE | WS_CHILD;
    tree = CreateWindowExW(0, WC_TREEVIEWW, NULL, style | WS_TABSTOP | TVS_HASLINES |
        TVS_EDITLABELS | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, 0,0,0,0, window, (HMENU)1, instance, NULL);
    list = CreateWindowExW(0, WC_LISTVIEWW, NULL, style | WS_TABSTOP | LVS_REPORT | LVS_AUTOARRANGE |
        LVS_EDITLABELS | LVS_SHAREIMAGELISTS | LVS_OWNERDATA | LVS_SHOWSELALWAYS, 0,0,0,0, window, (HMENU)2, instance, NULL);
    status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, style | SBARS_SIZEGRIP,
        0,0,0,0, window, (HMENU)3, instance, NULL);
    if (!tree || !list || !status) return FALSE;
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    WCHAR *labels[] = { L"名前", L"更新日時", L"種類", L"サイズ" };
    int widths[] = { 290, 155, 165, 100 };
    for (int i = 0; i < COL_COUNT; ++i) {
        LVCOLUMNW col = { .mask = LVCF_FMT | LVCF_TEXT | LVCF_WIDTH,
            .fmt = i == COL_SIZE ? LVCFMT_RIGHT : LVCFMT_LEFT, .cx = px(widths[i]), .pszText = labels[i] };
        ListView_InsertColumn(list, i, &col);
    }
    updateSortArrow();
    SHFILEINFOW info = {0};
    HIMAGELIST images = (HIMAGELIST)SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY,
        &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    folderIcon = info.iIcon;
    TreeView_SetImageList(tree, images, TVSIL_NORMAL);
    ListView_SetImageList(list, images, LVSIL_SMALL);
    HIMAGELIST largeImages = (HIMAGELIST)SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY,
        &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
    ListView_SetImageList(list, largeImages ? largeImages : images, LVSIL_NORMAL);
    layout();
    loadTreeRoots();
    return TRUE;
}

static void executeCommand(UINT command, const CommandTarget *target)
{
    switch (command) {
    case CMD_VIEW_DETAILS: case CMD_VIEW_ICONS: case CMD_VIEW_LIST:
        changeView(command);
        break;
    case FILE_CUT: case FILE_COPY: case FILE_PASTE: case CMD_DELETE:
        editFiles(command, target->destination);
        break;
    case RENAME_ITEM: beginRename(target->pane, target->node); break;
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
    case PROPERTIES: {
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
    case REFRESH: if (currentNode) navigate(currentNode, TRUE); break;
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
            TVHITTESTINFO hit = { .pt = { GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam) } };
            TreeView_HitTest(tree, &hit);
            if (hit.hItem && (hit.flags & TVHT_ONITEM)) {
                if (msg.message == WM_LBUTTONDOWN) launchTreeNode(hit.hItem);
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
    clearClickSelection();
    DestroyAcceleratorTable(accel);
    clearTypes();
    free(rows);
    free(entries);
    OleUninitialize();
    return 0;
}
