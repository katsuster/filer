#define _UNICODE
#define _WIN32_WINNT 0x0601
#include "tree.h"
#include <windowsx.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdlib.h>
#include "selection.h"
#include "fileops.h"
#include "filer.h"

static HWND tree;
static int folderIcon;
static HTREEITEM desktopNode, computerNode, controlPanelNode, recycleBinNode;
static WCHAR desktopPath[MAX_PATH];

HWND createTree(HWND owner, HINSTANCE instance, HIMAGELIST images, int icon)
{
    folderIcon = icon;
    DWORD style = WS_VISIBLE | WS_CHILD;
    tree = CreateWindowExW(0, WC_TREEVIEWW, NULL, style | WS_TABSTOP | TVS_HASLINES |
        TVS_EDITLABELS | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, 0,0,0,0, owner, (HMENU)1, instance, NULL);
    if (tree) TreeView_SetImageList(tree, images, TVSIL_NORMAL);
    return tree;
}

HTREEITEM treeComputer(void)
{
    return computerNode;
}

HTREEITEM treeControlPanel(void)
{
    return controlPanelNode;
}

HTREEITEM treeRecycleBin(void)
{
    return recycleBinNode;
}

static int specialFolderIcon(int csidl)
{
    int icon = folderIcon;
    PIDLIST_ABSOLUTE pidl = NULL;
    if (SHGetSpecialFolderLocation(NULL, csidl, &pidl) == S_OK) {
        SHFILEINFOW info = {0};
        if (SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof info,
                           SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
            icon = info.iIcon;
        CoTaskMemFree(pidl);
    }
    return icon;
}

void treeUpdateRecycleIcon(void)
{
    if (!recycleBinNode) return;
    int icon = specialFolderIcon(CSIDL_BITBUCKET);
    TVITEMW item = { .mask = TVIF_IMAGE | TVIF_SELECTEDIMAGE, .hItem = recycleBinNode,
                     .iImage = icon, .iSelectedImage = icon };
    TreeView_SetItem(tree, &item);
}

void nodeName(HTREEITEM node, WCHAR *name)
{
    TVITEMW item = { .mask = TVIF_TEXT, .hItem = node,
                     .pszText = name, .cchTextMax = MAX_PATH };
    name[0] = 0;
    TreeView_GetItem(tree, &item);
}

BOOL nodePath(HTREEITEM node, WCHAR *path)
{
    if (!node || node == computerNode || node == controlPanelNode || node == recycleBinNode) return FALSE;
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

static HTREEITEM insertNode(HTREEITEM parent, HTREEITEM after, WCHAR *name, int icon)
{
    TVINSERTSTRUCTW ins = { .hParent = parent, .hInsertAfter = after };
    ins.item.mask = TVIF_TEXT | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    ins.item.pszText = name;
    ins.item.cChildren = 1;
    ins.item.iImage = ins.item.iSelectedImage = icon;
    return TreeView_InsertItem(tree, &ins);
}

void populateTree(HTREEITEM node, Entry *items, int n)
{
    HTREEITEM child;
    while ((child = TreeView_GetChild(tree, node))) TreeView_DeleteItem(tree, child);
    int hasChildren = 0;
    for (int i = n - 1; i >= 0; --i) {
        if (!items[i].folder) continue;
        insertNode(node, TVI_FIRST, items[i].name, items[i].icon);
        hasChildren = 1;
    }
    TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = node, .cChildren = hasChildren };
    TreeView_SetItem(tree, &item);
}

static BOOL expandNode(HTREEITEM node)
{
    if (node == computerNode || node == controlPanelNode || node == recycleBinNode ||
        TreeView_GetChild(tree, node)) return TRUE;
    WCHAR path[MAX_PATH];
    if (!nodePath(node, path)) { report(L"フォルダー", ERROR_FILENAME_EXCED_RANGE); return FALSE; }
    Entry *items;
    int n;
    DWORD err = scanDirectory(path, TRUE, folderIcon, &items, &n);
    if (err) { report(path, err); return FALSE; }
    populateTree(node, items, n);
    free(items);
    return n > 0;
}

HTREEITEM findChildNode(HTREEITEM parent, const WCHAR *child, Entry *items, int n)
{
    // A previously expanded branch may predate the current listing.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt) populateTree(parent, items, n);
        for (HTREEITEM c = TreeView_GetChild(tree, parent); c; c = TreeView_GetNextSibling(tree, c)) {
            WCHAR name[MAX_PATH];
            nodeName(c, name);
            if (!wcscmp(name, child)) {
                TreeView_Expand(tree, parent, TVE_EXPAND);
                return c;
            }
        }
    }
    return NULL;
}

/* Resolve the requested folder through the tree without selecting intermediate rows. */
static HTREEITEM lookupFolder(const WCHAR *path, BOOL expand)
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
        if (expand) TreeView_Expand(tree, node, TVE_EXPAND);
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

HTREEITEM findFolderNode(const WCHAR *path)
{
    return lookupFolder(path, TRUE);
}

// Keep existing branches intact, especially the ancestors of the open folder.
void mergeTreeFolders(HTREEITEM node, Entry *items, int n, HTREEITEM active)
{
    HTREEITEM child = TreeView_GetChild(tree, node);
    if (!child) {
        populateTree(node, items, n);
        return;
    }
    while (active && TreeView_GetParent(tree, active) != node)
        active = TreeView_GetParent(tree, active);

    HTREEITEM after = TVI_FIRST;
    int i = 0;
    while (child || i < n) {
        WCHAR name[MAX_PATH];
        if (child) nodeName(child, name);
        int order = !child ? 1 : i == n ? -1 : StrCmpLogicalW(name, items[i].name);
        if (order > 0) {
            HTREEITEM added = insertNode(node, after, items[i].name, items[i].icon);
            if (added) after = added;
            ++i;
        } else {
            HTREEITEM next = TreeView_GetNextSibling(tree, child);
            if (!order || child == active) after = child;
            else TreeView_DeleteItem(tree, child);
            if (!order) ++i;
            child = next;
        }
    }
    TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = node,
                     .cChildren = TreeView_GetChild(tree, node) != NULL };
    TreeView_SetItem(tree, &item);
}

void refreshTreeFolder(HTREEITEM node, const WCHAR *path, HTREEITEM active)
{
    if (!node) node = lookupFolder(path, FALSE);
    if (!node || node == computerNode) return;
    if (!TreeView_GetChild(tree, node) && !TreeView_GetItemState(tree, node, TVIS_EXPANDED)) {
        // Let the next expansion enumerate a previously empty folder.
        TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = node, .cChildren = 1 };
        TreeView_SetItem(tree, &item);
        return;
    }
    Entry *items;
    int n;
    if (scanDirectory(path, TRUE, folderIcon, &items, &n)) return;
    mergeTreeFolders(node, items, n, active);
    free(items);
}

HTREEITEM loadTreeRoots(void)
{
    WCHAR cwd[MAX_PATH];
    DWORD len = GetCurrentDirectoryW(MAX_PATH, cwd);
    if (!len || len >= MAX_PATH || cwd[1] != L':') wcscpy(cwd, L"C:\\");
    SHSTOCKICONINFO stock = { .cbSize = sizeof stock };
    int icon = folderIcon;
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DESKTOPPC, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &stock)))
        icon = stock.iSysImageIndex;
    computerNode = insertNode(TVI_ROOT, TVI_FIRST, COMPUTER_LABEL, icon);
    HTREEITEM start = NULL;
    Entry *drives;
    int n;
    if (computerNode && !scanDrives(&drives, &n)) {
        populateTree(computerNode, drives, n);
        free(drives);
        TreeView_Expand(tree, computerNode, TVE_EXPAND);
        for (HTREEITEM drive = TreeView_GetChild(tree, computerNode); drive;
             drive = TreeView_GetNextSibling(tree, drive)) {
            WCHAR root[MAX_PATH];
            nodeName(drive, root);
            if (!start || !_wcsnicmp(root, cwd, 3)) start = drive;
        }
    }
    // Insert at the top. Keep the initial drive selection unchanged.
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT,
                         desktopPath) == S_OK && desktopPath[0]) {
        SHFILEINFOW info = {0};
        int icon = folderIcon;
        if (SHGetFileInfoW(desktopPath, 0, &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
            icon = info.iIcon;
        desktopNode = insertNode(TVI_ROOT, TVI_FIRST, L"デスクトップ", icon);
        if (!start) start = desktopNode;
    }
    controlPanelNode = insertNode(TVI_ROOT, TVI_LAST, CONTROL_PANEL_LABEL,
                                  specialFolderIcon(CSIDL_CONTROLS));
    if (controlPanelNode) {
        TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = controlPanelNode, .cChildren = 0 };
        TreeView_SetItem(tree, &item);
    }
    recycleBinNode = insertNode(TVI_ROOT, TVI_LAST, RECYCLE_BIN_LABEL,
                                specialFolderIcon(CSIDL_BITBUCKET));
    if (recycleBinNode) {
        TVITEMW item = { .mask = TVIF_CHILDREN, .hItem = recycleBinNode, .cChildren = 0 };
        TreeView_SetItem(tree, &item);
    }
    if (!start) start = computerNode;
    return start;
}

BOOL treeIsRegularFolder(HTREEITEM node)
{
    HTREEITEM parent = node ? TreeView_GetParent(tree, node) : NULL;
    return parent && parent != computerNode;
}

void treeBeginRename(HTREEITEM node)
{
    if (!treeIsRegularFolder(node)) return;
    SetFocus(tree);
    TreeView_SelectItem(tree, node);
    if (TreeView_GetSelection(tree) == node) TreeView_EditLabel(tree, node);
}

static BOOL finishTreeRename(const TVITEMW *item)
{
    HTREEITEM parent = TreeView_GetParent(tree, item->hItem);
    if (!parent || parent == computerNode || !item->pszText || item->hItem != TreeView_GetSelection(tree)) return FALSE;
    WCHAR base[MAX_PATH], oldName[MAX_PATH];
    nodeName(item->hItem, oldName);
    if (!nodePath(parent, base) || !renameItem(base, oldName, item->pszText)) return FALSE;
    treeRenamed(item->hItem, base, item->pszText);
    return TRUE;
}

HTREEITEM treeContextNode(POINT point, BOOL keyboard, RECT *rect)
{
    if (keyboard) {
        HTREEITEM node = TreeView_GetSelection(tree);
        if (node) {
            TreeView_EnsureVisible(tree, node);
            TreeView_GetItemRect(tree, node, rect, TRUE);
        }
        return node;
    }
    TVHITTESTINFO hit = { .pt = point };
    TreeView_HitTest(tree, &hit);
    return (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT | TVHT_ONITEMBUTTON)) ? hit.hItem : NULL;
}

HTREEITEM treeItemAt(POINT point)
{
    TVHITTESTINFO hit = { .pt = point };
    TreeView_HitTest(tree, &hit);
    return (hit.flags & TVHT_ONITEM) ? hit.hItem : NULL;
}

static HTREEITEM treeDropNode(POINT point)
{
    TVHITTESTINFO hit = { .pt = point };
    TreeView_HitTest(tree, &hit);
    HTREEITEM node = (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT | TVHT_ONITEMBUTTON)) ? hit.hItem : NULL;
    return node && node != computerNode && node != controlPanelNode ? node : NULL;
}

BOOL treeDropDestination(POINT point, WCHAR *path)
{
    HTREEITEM node = treeDropNode(point);
    if (!node) return FALSE;
    if (node == recycleBinNode) {
        wcscpy(path, RECYCLE_BIN_TARGET);
        return TRUE;
    }
    return nodePath(node, path);
}

void treeUpdateDropTarget(POINT point, BOOL active)
{
    static HTREEITEM hoverNode;
    static DWORD hoverSince, lastScroll;
    if (!active) {
        hoverNode = NULL;
        TreeView_SelectDropTarget(tree, NULL);
        return;
    }
    DWORD now = GetTickCount();
    RECT rc;
    GetClientRect(tree, &rc);
    int margin = px(20);
    if (now - lastScroll >= 120) {
        if (point.y < margin) {
            SendMessageW(tree, WM_VSCROLL, SB_LINEUP, 0);
            lastScroll = now;
        } else if (point.y > rc.bottom - margin) {
            SendMessageW(tree, WM_VSCROLL, SB_LINEDOWN, 0);
            lastScroll = now;
        }
    }
    HTREEITEM node = treeDropNode(point);
    TreeView_SelectDropTarget(tree, node);
    if (node != hoverNode) {
        hoverNode = node;
        hoverSince = now;
    } else if (node && now - hoverSince >= 800 &&
               !(TreeView_GetItemState(tree, node, TVIS_EXPANDED) & TVIS_EXPANDED)) {
        TreeView_Expand(tree, node, TVE_EXPAND);
        hoverSince = now;
    }
}

LRESULT treeNotify(NMHDR *hdr)
{
    if (hdr->code == TVN_BEGINLABELEDITW)
        return !treeIsRegularFolder(((NMTVDISPINFOW *)hdr)->item.hItem);
    if (hdr->code == TVN_ENDLABELEDITW)
        return finishTreeRename(&((NMTVDISPINFOW *)hdr)->item);
    // NM_CLICK also fires on a row already highlighted by the keyboard.
    if (hdr->code == NM_CLICK) {
        DWORD pos = GetMessagePos();
        POINT point = { GET_X_LPARAM(pos), GET_Y_LPARAM(pos) };
        ScreenToClient(tree, &point);
        HTREEITEM node = treeItemAt(point);
        if (node) openNode(node);
        return 0;
    }
    NMTREEVIEWW *event = (NMTREEVIEWW *)hdr;
    if (hdr->code == TVN_BEGINDRAGW || hdr->code == TVN_BEGINRDRAGW) {
        if (treeIsRegularFolder(event->itemNew.hItem))
            dragTreeNode(event->itemNew.hItem, event->ptDrag, hdr->code == TVN_BEGINRDRAGW);
        return 0;
    }
    if (hdr->code == TVN_ITEMEXPANDINGW && event->action == TVE_EXPAND)
        return !expandNode(event->itemNew.hItem);
    return 0;
}
