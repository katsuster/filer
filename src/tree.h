#ifndef FILER_TREE_H
#define FILER_TREE_H

#include "directory.h"
#include <commctrl.h>

#define COMPUTER_LABEL L"マイコンピュータ"
#define CONTROL_PANEL_LABEL L"コントロール パネル"
#define RECYCLE_BIN_LABEL L"ごみ箱"

HWND createTree(HWND owner, HINSTANCE instance, HIMAGELIST images, int icon);
HTREEITEM loadTreeRoots(void);
HTREEITEM treeComputer(void);
HTREEITEM treeControlPanel(void);
HTREEITEM treeRecycleBin(void);
void treeUpdateRecycleIcon(void);
void nodeName(HTREEITEM node, WCHAR *name);
BOOL nodePath(HTREEITEM node, WCHAR *path);
void populateTree(HTREEITEM node, Entry *items, int n);
HTREEITEM findFolderNode(const WCHAR *path);
void mergeTreeFolders(HTREEITEM node, Entry *items, int n, HTREEITEM active);
void refreshTreeFolder(HTREEITEM node, const WCHAR *path, HTREEITEM active);
HTREEITEM findChildNode(HTREEITEM parent, const WCHAR *child, Entry *items, int n);
BOOL treeIsRegularFolder(HTREEITEM node);
void treeBeginRename(HTREEITEM node);
HTREEITEM treeContextNode(POINT point, BOOL keyboard, RECT *rect);
HTREEITEM treeItemAt(POINT point);
BOOL treeDropDestination(POINT point, WCHAR *path);
void treeUpdateDropTarget(POINT point, BOOL active);
LRESULT treeNotify(NMHDR *hdr);

#endif
