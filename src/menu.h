#ifndef FILER_MENU_H
#define FILER_MENU_H

#include <windows.h>

enum {
    OPEN = 101, UP, REFRESH, QUIT, FOCUS_TREE, FOCUS_LIST, RENAME_ITEM, OPEN_NEW,
    HISTORY_BACK, HISTORY_FORWARD, NEW_FOLDER, NEW_FILE,
    COPY_PATH = 201, PROPERTIES, TOGGLE, RESTORE_ITEM, EMPTY_RECYCLE_BIN,
    FILE_CUT = 301, FILE_COPY, FILE_PASTE, CMD_DELETE,
    CMD_VIEW_ICONS = 401, CMD_VIEW_LIST, CMD_VIEW_DETAILS
};

typedef struct {
    UINT viewMode;
    BOOL canBack, canForward, canGoUp;
    BOOL canOpen, canCreate, canEdit, canDelete, canRename, canPaste;
} MenuState;

typedef enum {
    MENU_TREE_BACKGROUND, MENU_TREE_ITEM, MENU_TREE_ACTION, MENU_RECYCLE_TREE,
    MENU_LIST_BACKGROUND, MENU_FILE, MENU_FOLDER,
    MENU_RECYCLE_ITEM, MENU_RECYCLE_BACKGROUND
} MenuTarget;

typedef struct {
    MenuTarget target;
    BOOL expanded, hasPath, canTransfer, showPaste, canEmptyRecycle;
} PopupContext;

HMENU createMenuBar(void);
void updateMenuBar(HMENU bar, const MenuState *state);
UINT showContextMenu(HWND owner, POINT screen, const MenuState *state, const PopupContext *context);
HACCEL createAccelerators(void);

#endif
