#include "history.h"
#include <string.h>

void historyRecord(History *h, const wchar_t *path)
{
    if (h->restoring || wcslen(path) >= PATH_CAPACITY) return;
    if (h->count) {
        if (!wcscmp(h->paths[h->position], path)) return;
        h->count = h->position + 1;
    }
    if (h->count == HISTORY_CAPACITY) {
        --h->count;
        memmove(h->paths, h->paths + 1, h->count * sizeof h->paths[0]);
    }
    h->position = h->count++;
    wcscpy(h->paths[h->position], path);
}

bool historyCanMove(const History *h, int direction)
{
    if (h->restoring) return false;
    return (direction == -1 && h->position > 0) ||
           (direction == 1 && h->position + 1 < h->count);
}

bool historyMove(History *h, int direction, bool (*visit)(const wchar_t *))
{
    if (!historyCanMove(h, direction)) return false;
    // Tree selection calls historyRecord synchronously. Do not truncate the forward path.
    h->restoring = true;
    int original = h->position;
    for (int i = original + direction; i >= 0 && i < h->count; i += direction) {
        if (!wcscmp(h->paths[original], h->paths[i])) continue;
        if (visit(h->paths[i])) {
            h->position = i;
            break;
        }
    }
    h->restoring = false;
    return h->position != original;
}

void historyRename(History *h, const wchar_t *from, const wchar_t *to)
{
    size_t oldLen = wcslen(from), newLen = wcslen(to);
    for (int i = 0; i < h->count; ++i) {
        wchar_t *path = h->paths[i];
        if (wcsncmp(path, from, oldLen) || (path[oldLen] && path[oldLen] != L'\\')) continue;
        size_t tail = wcslen(path + oldLen) + 1;
        if (newLen + tail > PATH_CAPACITY) continue;
        wmemmove(path + newLen, path + oldLen, tail);
        wmemcpy(path, to, newLen);
    }
}
