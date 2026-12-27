#include "menu.h"

enum { FILE_MENU_INDEX = 0, NEW_MENU_INDEX = 0, VIEW_MENU_INDEX = 2 };

static void enableCommand(HMENU menu, UINT command, BOOL enabled)
{
    EnableMenuItem(menu, command, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
}

static void addTransferItems(HMENU menu, BOOL shortcuts)
{
    AppendMenuW(menu, MF_STRING, FILE_CUT, shortcuts ? L"切り取り(&X)\tCtrl+X" : L"切り取り(&X)");
    AppendMenuW(menu, MF_STRING, FILE_COPY, shortcuts ? L"コピー(&C)\tCtrl+C" : L"コピー(&C)");
}

typedef enum { NO_PASTE, PASTE_HERE, PASTE_INTO_FOLDER } PasteMode;

static void addEditItems(HMENU menu, BOOL selection, PasteMode paste)
{
    if (selection) addTransferItems(menu, TRUE);
    if (paste != NO_PASTE)
        AppendMenuW(menu, MF_STRING, FILE_PASTE,
                    paste == PASTE_HERE ? L"貼り付け(&V)\tCtrl+V" : L"貼り付け(&V)");
    if (selection) {
        AppendMenuW(menu, MF_STRING, CMD_DELETE, L"削除(&D)\tDel");
        AppendMenuW(menu, MF_STRING, RENAME_ITEM, L"名前の変更(&M)\tF2");
    }
}

static void addNewMenu(HMENU menu)
{
    HMENU items = CreatePopupMenu();
    if (!items) return;
    AppendMenuW(items, MF_STRING, NEW_FOLDER, L"フォルダー(&F)");
    AppendMenuW(items, MF_STRING, NEW_FILE, L"空のファイル(&E)");
    if (!AppendMenuW(menu, MF_POPUP, (UINT_PTR)items, L"新規作成(&N)"))
        DestroyMenu(items);
}

static void addViewItems(HMENU menu)
{
    AppendMenuW(menu, MF_STRING, CMD_VIEW_ICONS, L"アイコン(&I)");
    AppendMenuW(menu, MF_STRING, CMD_VIEW_LIST, L"一覧(&S)");
    AppendMenuW(menu, MF_STRING, CMD_VIEW_DETAILS, L"詳細(&D)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
}

static void addNavigationItems(HMENU menu)
{
    AppendMenuW(menu, MF_STRING, HISTORY_BACK, L"戻る(&B)\tAlt+← / Backspace");
    AppendMenuW(menu, MF_STRING, HISTORY_FORWARD, L"進む(&F)\tAlt+→");
    AppendMenuW(menu, MF_STRING, UP, L"上の階層へ(&U)\tAlt+↑");
    AppendMenuW(menu, MF_STRING, REFRESH, L"最新の情報に更新(&R)\tF5");
}

static void updateViewItems(HMENU menu, const MenuState *state)
{
    CheckMenuRadioItem(menu, CMD_VIEW_ICONS, CMD_VIEW_DETAILS, state->viewMode, MF_BYCOMMAND);
    enableCommand(menu, HISTORY_BACK, state->canBack);
    enableCommand(menu, HISTORY_FORWARD, state->canForward);
}

HMENU createMenuBar(void)
{
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    HMENU edit = CreatePopupMenu();
    HMENU view = CreatePopupMenu();

    addNewMenu(file);
    AppendMenuW(file, MF_STRING, OPEN, L"開く(&O)\tEnter");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, QUIT, L"終了(&X)\tAlt+F4");
    addEditItems(edit, TRUE, PASTE_HERE);
    addViewItems(view);
    addNavigationItems(view);
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, FOCUS_TREE, L"フォルダーツリー(&T)\tCtrl+1");
    AppendMenuW(view, MF_STRING, FOCUS_LIST, L"ファイル一覧(&L)\tCtrl+2");

    AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"ファイル(&F)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)edit, L"編集(&E)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"表示(&V)");
    return bar;
}

void updateMenuBar(HMENU bar, const MenuState *state)
{
    enableCommand(bar, OPEN, state->canOpen);
    enableCommand(bar, FILE_CUT, state->canEdit);
    enableCommand(bar, FILE_COPY, state->canEdit);
    enableCommand(bar, FILE_PASTE, state->canPaste);
    enableCommand(bar, CMD_DELETE, state->canDelete);
    enableCommand(bar, RENAME_ITEM, state->canRename);
    EnableMenuItem(GetSubMenu(bar, FILE_MENU_INDEX), NEW_MENU_INDEX,
                   MF_BYPOSITION | (state->canCreate ? MF_ENABLED : MF_GRAYED));
    updateViewItems(GetSubMenu(bar, VIEW_MENU_INDEX), state);
}

UINT showContextMenu(HWND owner, POINT screen, const MenuState *state, const PopupContext *context)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;
    MenuTarget target = context->target;
    if (target == MENU_LIST_BACKGROUND || target == MENU_TREE_BACKGROUND ||
        target == MENU_RECYCLE_BACKGROUND) {
        if (target != MENU_TREE_BACKGROUND) addViewItems(menu);
        addNavigationItems(menu);
        updateViewItems(menu, state);
        enableCommand(menu, UP, state->canGoUp);
        if (target == MENU_RECYCLE_BACKGROUND) {
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, EMPTY_RECYCLE_BIN, L"ごみ箱を空にする(&B)");
            enableCommand(menu, EMPTY_RECYCLE_BIN, context->canEmptyRecycle);
        }
    } else if (target == MENU_RECYCLE_ITEM) {
        AppendMenuW(menu, MF_STRING, RESTORE_ITEM, L"元に戻す(&E)");
        SetMenuDefaultItem(menu, RESTORE_ITEM, FALSE);
        AppendMenuW(menu, MF_STRING, CMD_DELETE, L"削除(&D)\tDel");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, PROPERTIES, L"プロパティ(&P)");
    } else if (target == MENU_RECYCLE_TREE) {
        AppendMenuW(menu, MF_STRING, OPEN, L"開く(&O)");
        SetMenuDefaultItem(menu, OPEN, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, EMPTY_RECYCLE_BIN, L"ごみ箱を空にする(&B)");
        enableCommand(menu, EMPTY_RECYCLE_BIN, context->canEmptyRecycle);
    } else {
        AppendMenuW(menu, MF_STRING, OPEN, L"開く(&O)");
        SetMenuDefaultItem(menu, OPEN, FALSE);
        if (target != MENU_FILE && target != MENU_TREE_ACTION)
            AppendMenuW(menu, MF_STRING, OPEN_NEW, L"新しいウィンドウで開く(&N)\tCtrl+Enter");
        if (target == MENU_TREE_ITEM) {
            AppendMenuW(menu, MF_STRING, RENAME_ITEM, L"名前の変更(&M)\tF2");
            AppendMenuW(menu, MF_STRING, TOGGLE,
                        context->expanded ? L"折りたたむ(&E)" : L"展開(&E)");
        }
    }
    if (context->hasPath) {
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        if (state->canEdit || context->canTransfer || context->showPaste) {
            PasteMode paste = NO_PASTE;
            if (context->showPaste)
                paste = target == MENU_LIST_BACKGROUND ? PASTE_HERE : PASTE_INTO_FOLDER;
            if (target == MENU_TREE_ITEM && context->canTransfer)
                addTransferItems(menu, FALSE);
            addEditItems(menu, state->canEdit, paste);
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        }
        if (target == MENU_LIST_BACKGROUND && state->canCreate) {
            addNewMenu(menu);
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        }
        AppendMenuW(menu, MF_STRING, COPY_PATH, L"パスをコピー(&A)");
        AppendMenuW(menu, MF_STRING, PROPERTIES, L"プロパティ(&P)");
    }
    if (target == MENU_TREE_ITEM || state->canEdit)
        enableCommand(menu, RENAME_ITEM, state->canRename);
    if (context->showPaste) enableCommand(menu, FILE_PASTE, state->canPaste);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                  screen.x, screen.y, 0, owner, NULL);
    DestroyMenu(menu);
    return command;
}

HACCEL createAccelerators(void)
{
    ACCEL keys[] = {
        { FVIRTKEY | FCONTROL, VK_RETURN, OPEN_NEW },
        { FVIRTKEY, VK_F2, RENAME_ITEM },
        { FVIRTKEY | FCONTROL, 'C', FILE_COPY }, { FVIRTKEY | FCONTROL, 'X', FILE_CUT },
        { FVIRTKEY | FCONTROL, 'V', FILE_PASTE },
        { FVIRTKEY, VK_DELETE, CMD_DELETE }, { FVIRTKEY | FSHIFT, VK_DELETE, CMD_DELETE },
        { FVIRTKEY, VK_BACK, HISTORY_BACK },
        { FVIRTKEY | FALT, VK_LEFT, HISTORY_BACK },
        { FVIRTKEY | FALT, VK_RIGHT, HISTORY_FORWARD },
        { FVIRTKEY, VK_F5, REFRESH }, { FVIRTKEY | FALT, VK_UP, UP },
        { FVIRTKEY | FCONTROL, '1', FOCUS_TREE }, { FVIRTKEY | FCONTROL, '2', FOCUS_LIST }
    };
    return CreateAcceleratorTableW(keys, ARRAYSIZE(keys));
}
