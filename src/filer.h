#ifndef FILER_FILER_H
#define FILER_FILER_H

#include <windows.h>
#include <commctrl.h>
#include <stdbool.h>

/* Window services and actions shared by the two views. */
int px(int value);
int unpx(int value);
void report(const WCHAR *path, DWORD code);
const WCHAR *currentPath(void);
BOOL openNode(HTREEITEM node);
void openEntry(int index, bool separate);
BOOL renameItem(const WCHAR *base, const WCHAR *oldName, const WCHAR *name);
void treeRenamed(HTREEITEM node, const WCHAR *base, const WCHAR *name);
void listRenamed(const WCHAR *name);
void dragSelection(POINT origin, BOOL rightButton);
void dragTreeNode(HTREEITEM node, POINT origin, BOOL rightButton);
void requestStatusUpdate(void);
void requestColumnsSave(void);

#endif
