#define _UNICODE
#define _WIN32_WINNT 0x0601
#include "list.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wctype.h>
#include "filer.h"
#include "menu.h"

static HWND list;
static BOOL showingDrives;
static int count;
static UINT viewMode = CMD_VIEW_DETAILS;
// The tree uses the original name order. Only the file view reorders rows.
typedef struct {
    Entry *entry;
    const WCHAR *type;
    UINT state;
} Row;
enum { COL_NAME, COL_MODIFIED, COL_TYPE, COL_SIZE, COL_COUNT };
_Static_assert((int)COL_COUNT == (int)DETAIL_COLUMN_COUNT, "Detail column count must match");
static int detailWidths[COL_COUNT] = { 290, 155, 165, 100 };
static int savedWidths[COL_COUNT] = { 290, 155, 165, 100 };
static int sortColumn = COL_NAME;
static BOOL descending;
static Row *rows;

bool nextSelected(int *row, SelectedItem *item)
{
    *row = ListView_GetNextItem(list, *row, LVNI_SELECTED);
    if (*row < 0 || *row >= count) return false;
    const Entry *e = rows[*row].entry;
    *item = (SelectedItem){ e->name, e->size, e->folder };
    return true;
}

int listSelectedPidls(void ***out)
{
    *out = NULL;
    int n = ListView_GetSelectedCount(list);
    if (n <= 0) return 0;
    void **pidls = calloc((size_t)n, sizeof *pidls);
    if (!pidls) return -1;
    int row = -1, collected = 0;
    while ((row = ListView_GetNextItem(list, row, LVNI_SELECTED)) >= 0 && row < count && collected < n) {
        if (rows[row].entry->pidl) pidls[collected++] = rows[row].entry->pidl;
    }
    if (!collected) {
        free(pidls);
        return 0;
    }
    *out = pidls;
    return collected;
}

static int *clickRows;
static int clickRow, clickCount;
static int dropHighlightRow = -1;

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
    dropHighlightRow = -1;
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

static void captureDetailWidths(void)
{
    if (viewMode != CMD_VIEW_DETAILS || !list) return;
    for (int i = 0; i < COL_COUNT; ++i) {
        int currentPx = ListView_GetColumnWidth(list, i);
        if (currentPx > 0 && currentPx != px(detailWidths[i]))
            detailWidths[i] = unpx(currentPx);
    }
}

static void applyDetailWidths(void)
{
    if (!list) return;
    for (int i = 0; i < COL_COUNT; ++i)
        ListView_SetColumnWidth(list, i, px(detailWidths[i]));
}

void listSyncDetailColumns(BOOL persist)
{
    captureDetailWidths();
    if (!persist) return;
    BOOL changed = FALSE;
    for (int i = 0; i < COL_COUNT; ++i) {
        if (detailWidths[i] != savedWidths[i]) {
            changed = TRUE;
            break;
        }
    }
    if (!changed) return;
    if (saveDetailColumns(detailWidths)) {
        for (int i = 0; i < COL_COUNT; ++i)
            savedWidths[i] = detailWidths[i];
    }
}

static LRESULT CALLBACK listSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR id, DWORD_PTR data)
{
    (void)data;
    if (msg == WM_NOTIFY && viewMode == CMD_VIEW_DETAILS) {
        const NMHDR *hdr = (const NMHDR *)lp;
        if (hdr->code == HDN_ENDTRACKW || hdr->code == HDN_DIVIDERDBLCLICKW)
            requestColumnsSave();
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, listSubclassProc, id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

HWND createList(HWND owner, HINSTANCE instance, HIMAGELIST images,
                const int initialWidths[DETAIL_COLUMN_COUNT])
{
    DWORD style = WS_VISIBLE | WS_CHILD;
    list = CreateWindowExW(0, WC_LISTVIEWW, NULL, style | WS_TABSTOP | LVS_REPORT | LVS_AUTOARRANGE |
        LVS_EDITLABELS | LVS_SHAREIMAGELISTS | LVS_OWNERDATA | LVS_SHOWSELALWAYS, 0,0,0,0, owner, (HMENU)2, instance, NULL);
    if (!list) return NULL;
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    WCHAR *labels[] = { L"名前", L"更新日時", L"種類", L"サイズ" };
    for (int i = 0; i < COL_COUNT; ++i) {
        detailWidths[i] = savedWidths[i] = initialWidths[i];
        LVCOLUMNW col = { .mask = LVCF_FMT | LVCF_TEXT | LVCF_WIDTH,
            .fmt = i == COL_SIZE ? LVCFMT_RIGHT : LVCFMT_LEFT, .cx = px(detailWidths[i]), .pszText = labels[i] };
        ListView_InsertColumn(list, i, &col);
    }
    SetWindowSubclass(list, listSubclassProc, 1, 0);
    updateSortArrow();
    SHFILEINFOW info = {0};
    ListView_SetImageList(list, images, LVSIL_SMALL);
    HIMAGELIST largeImages = (HIMAGELIST)SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY,
        &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
    ListView_SetImageList(list, largeImages ? largeImages : images, LVSIL_NORMAL);
    return list;
}

void freeList(void)
{
    clearClickSelection();
    clearTypes();
    free(rows);
}

BOOL listSetEntries(Entry *items, int n, BOOL drives)
{
    Row *newRows = n ? calloc(n, sizeof *newRows) : NULL;
    if (n && !newRows) return FALSE;
    for (int i = 0; i < n; ++i) newRows[i].entry = &items[i];
    clearClickSelection();
    dropHighlightRow = -1;
    ListView_SetItemCount(list, 0);
    clearTypes();
    free(rows);
    rows = newRows;
    showingDrives = drives;
    count = n;
    if (n > 1 && (sortColumn != COL_NAME || descending)) orderRows();
    ListView_SetItemCount(list, count);
    if (count) ListView_EnsureVisible(list, 0, FALSE);
    return TRUE;
}

const Entry *listEntry(int row)
{
    return row >= 0 && row < count ? rows[row].entry : NULL;
}

UINT listViewMode(void)
{
    return viewMode;
}

static bool confirmOpen(int n)
{
    WCHAR message[128];
    swprintf(message, ARRAYSIZE(message), L"選択した %d 件をすべて開きますか？", n);
    return MessageBoxW(GetParent(list), message, L"複数の項目を開く",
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

void openSelection(int index, bool separate)
{
    int n = ListView_GetSelectedCount(list);
    if (!n) {
        openEntry(index, separate);
        return;
    }
    int *indices = selectedRows(n);
    if (!indices) { report(currentPath(), ERROR_OUTOFMEMORY); return; }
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
        if (showingDrives || (!e->modified.dwLowDateTime && !e->modified.dwHighDateTime)) break;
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

BOOL listCanRename(void)
{
    return currentPath()[0] && ListView_GetSelectedCount(list) == 1;
}

void listBeginRename(void)
{
    if (!listCanRename()) return;
    SetFocus(list);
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

static BOOL finishListRename(const LVITEMW *item)
{
    int row = item->iItem;
    if (!currentPath()[0] || row < 0 || row >= count || !item->pszText) return FALSE;
    if (!renameItem(currentPath(), rows[row].entry->name, item->pszText)) return FALSE;
    wcscpy(rows[row].entry->name, item->pszText);
    listRenamed(item->pszText);
    return TRUE;
}

BOOL listSelectName(const WCHAR *name)
{
    for (int i = 0; i < count; ++i) {
        if (wcscmp(rows[i].entry->name, name)) continue;
        ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetSelectionMark(list, i);
        ListView_EnsureVisible(list, i, FALSE);
        return TRUE;
    }
    return FALSE;
}

void changeView(UINT mode)
{
    if (mode == viewMode) return;
    if (viewMode == CMD_VIEW_DETAILS) captureDetailWidths();
    int anchor = ListView_GetNextItem(list, -1, LVNI_FOCUSED);
    if (anchor < 0) anchor = ListView_GetNextItem(list, -1, LVNI_SELECTED);

    // Keep the virtual list, its selection and the report columns intact.
    LONG_PTR style = GetWindowLongPtrW(list, GWL_STYLE) & ~LVS_TYPEMASK;
    style |= mode == CMD_VIEW_ICONS ? LVS_ICON : mode == CMD_VIEW_LIST ? LVS_LIST : LVS_REPORT;
    SetWindowLongPtrW(list, GWL_STYLE, style);
    if (mode == CMD_VIEW_LIST) ListView_SetColumnWidth(list, 0, px(190));
    if (mode == CMD_VIEW_ICONS) ListView_SetIconSpacing(list, px(108), px(86));
    viewMode = mode;
    if (mode == CMD_VIEW_DETAILS) {
        applyDetailWidths();
        updateSortArrow();
    }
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
BOOL handleListClick(const MSG *msg)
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

int listContextRow(POINT point, BOOL keyboard, RECT *rect)
{
    int row;
    if (keyboard) {
        row = ListView_GetNextItem(list, -1, LVNI_FOCUSED | LVNI_SELECTED);
        if (row < 0) row = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (row >= 0) {
            ListView_EnsureVisible(list, row, FALSE);
            ListView_GetItemRect(list, row, rect, LVIR_BOUNDS);
        }
    } else {
        row = listRowAt(point);
        if (row >= 0 && !ListView_GetItemState(list, row, LVIS_SELECTED)) {
            ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
            ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }
    return row;
}

static int listDropFolderRow(POINT point)
{
    int row = listRowAt(point);
    return row >= 0 && row < count && rows[row].entry->folder ? row : -1;
}

BOOL listDropDestination(POINT point, WCHAR *path)
{
    int row = listDropFolderRow(point);
    if (row >= 0) return joinPath(path, currentPath(), rows[row].entry->name);
    const WCHAR *base = currentPath();
    if (!base[0]) return FALSE;
    wcscpy(path, base);
    return TRUE;
}

void listUpdateDropTarget(POINT point, BOOL active)
{
    int next = active ? listDropFolderRow(point) : -1;
    if (next == dropHighlightRow) return;
    if (dropHighlightRow >= 0 && dropHighlightRow < count)
        ListView_SetItemState(list, dropHighlightRow, 0, LVIS_DROPHILITED);
    dropHighlightRow = next;
    if (dropHighlightRow >= 0)
        ListView_SetItemState(list, dropHighlightRow, LVIS_DROPHILITED, LVIS_DROPHILITED);
}

static const WCHAR *entryName(int row)
{
    return rows[row].entry->name;
}

LRESULT listNotify(NMHDR *hdr)
{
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
        return !listCanRename();
    case LVN_ENDLABELEDITW:
        return finishListRename(&((NMLVDISPINFOW *)hdr)->item);
    case LVN_GETDISPINFOW:
        display(&((NMLVDISPINFOW *)hdr)->item);
        break;
    case LVN_ITEMCHANGED:
    case LVN_ODSTATECHANGED:
        requestStatusUpdate();
        break;
    case LVN_BEGINDRAG:
    case LVN_BEGINRDRAG:
        clearClickSelection();
        dragSelection(((NMLISTVIEW *)hdr)->ptAction, hdr->code == LVN_BEGINRDRAG);
        break;
    case LVN_ITEMACTIVATE: {
        int index = ((NMITEMACTIVATE *)hdr)->iItem;
        openSelection(index, GetKeyState(VK_CONTROL) & 0x8000);
        break;
    }
    }
    return 0;
}
