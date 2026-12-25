#ifndef FILER_HISTORY_H
#define FILER_HISTORY_H

#include "selection.h"

/* Includes the current location. */
enum { HISTORY_CAPACITY = 20 };
_Static_assert(HISTORY_CAPACITY > 0, "History must hold the current location");

typedef struct {
    wchar_t paths[HISTORY_CAPACITY][PATH_CAPACITY];
    int count, position;
    bool restoring;
} History;

void historyRecord(History *history, const wchar_t *path);
bool historyCanMove(const History *history, int direction);
bool historyMove(History *history, int direction, bool (*visit)(const wchar_t *path));
void historyRename(History *history, const wchar_t *from, const wchar_t *to);

#endif
