#define _UNICODE
#define _WIN32_WINNT 0x0601
#include "settings.h"
#include <shlwapi.h>
#include <stdio.h>
#include "selection.h"

enum { MIN_COLUMN_WIDTH = 24, MAX_COLUMN_WIDTH = 4000 };

static const int defaultDetailColumns[DETAIL_COLUMN_COUNT] = { 290, 155, 165, 100 };
static const WCHAR *const detailColumnKeys[DETAIL_COLUMN_COUNT] = {
    L"Name", L"Modified", L"Type", L"Size"
};

static BOOL settingsPath(WCHAR *out)
{
    WCHAR exe[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    if (!len || len >= ARRAYSIZE(exe)) return FALSE;
    PathRemoveFileSpecW(exe);
    return joinPath(out, exe, L"filer.ini");
}

static int clampWidth(int value, int fallback)
{
    if (value <= 0) return fallback;
    if (value < MIN_COLUMN_WIDTH) return MIN_COLUMN_WIDTH;
    if (value > MAX_COLUMN_WIDTH) return MAX_COLUMN_WIDTH;
    return value;
}

void loadSettings(Settings *settings)
{
    for (int i = 0; i < DETAIL_COLUMN_COUNT; ++i)
        settings->detailColumns[i] = defaultDetailColumns[i];

    WCHAR path[MAX_PATH];
    if (!settingsPath(path)) return;
    for (int i = 0; i < DETAIL_COLUMN_COUNT; ++i) {
        int value = (int)GetPrivateProfileIntW(L"Details", detailColumnKeys[i], -1, path);
        if (value > 0)
            settings->detailColumns[i] = clampWidth(value, defaultDetailColumns[i]);
    }
}

BOOL saveDetailColumns(const int widths[DETAIL_COLUMN_COUNT])
{
    WCHAR path[MAX_PATH];
    if (!settingsPath(path)) return FALSE;
    BOOL ok = TRUE;
    for (int i = 0; i < DETAIL_COLUMN_COUNT; ++i) {
        WCHAR buf[32];
        int width = clampWidth(widths[i], defaultDetailColumns[i]);
        swprintf(buf, ARRAYSIZE(buf), L"%d", width);
        if (!WritePrivateProfileStringW(L"Details", detailColumnKeys[i], buf, path))
            ok = FALSE;
    }
    return ok;
}
