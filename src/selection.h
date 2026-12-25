#ifndef FILER_SELECTION_H
#define FILER_SELECTION_H

#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

enum { PATH_CAPACITY = 260 };

typedef struct {
    const wchar_t *name;
    uint64_t size;
    bool folder;
} SelectedItem;

/* Start at -1 and advance to the next selected row, or return false at the end. */
typedef bool (*NextSelected)(int *row, SelectedItem *item);

bool validItemName(const wchar_t *name);
int findPrefix(const wchar_t *prefix, int start, int count, const wchar_t *(*nameAt)(int));
bool joinPath(wchar_t *out, const wchar_t *base, const wchar_t *name);
bool newItemPath(wchar_t *out, const wchar_t *base, bool folder, unsigned number);
uint64_t selectedBytes(NextSelected next);
/* Returns the number of characters including both final NULs, or zero on error. */
size_t selectedPaths(wchar_t *out, size_t capacity, const wchar_t *base,
                     int expected, NextSelected next);

void openRows(const int *rows, int n, bool separate,
              bool (*confirm)(int), void (*openItem)(int, bool));

#endif
