#ifndef FILER_SETTINGS_H
#define FILER_SETTINGS_H

#include <windows.h>

enum { DETAIL_COLUMN_COUNT = 4 };

typedef struct {
    int detailColumns[DETAIL_COLUMN_COUNT];
} Settings;

void loadSettings(Settings *settings);
BOOL saveDetailColumns(const int widths[DETAIL_COLUMN_COUNT]);

#endif
