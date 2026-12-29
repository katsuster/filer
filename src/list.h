#ifndef FILER_LIST_H
#define FILER_LIST_H

#include "directory.h"
#include "selection.h"
#include "settings.h"
#include <commctrl.h>

HWND createList(HWND owner, HINSTANCE instance, HIMAGELIST images,
                const int initialWidths[DETAIL_COLUMN_COUNT]);
void freeList(void);
void listSyncDetailColumns(BOOL persist);
/* Borrows items until the next successful replacement or freeList. */
BOOL listSetEntries(Entry *items, int n, BOOL drives);
const Entry *listEntry(int row);
UINT listViewMode(void);
void changeView(UINT mode);
bool nextSelected(int *row, SelectedItem *item);
int listSelectedPidls(void ***out);
void openSelection(int index, bool separate);
BOOL listCanRename(void);
void listBeginRename(void);
BOOL listSelectName(const WCHAR *name);
int listContextRow(POINT point, BOOL keyboard, RECT *rect);
BOOL listDropDestination(POINT point, WCHAR *path);
void listUpdateDropTarget(POINT point, BOOL active);
BOOL handleListClick(const MSG *msg);
LRESULT listNotify(NMHDR *hdr);

#endif
