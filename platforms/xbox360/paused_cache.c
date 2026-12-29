#include "paused_cache.h"

#include <stdlib.h>
#include <string.h>

bool paused_cache_add(PausedInstall **list, size_t *count, const PausedInstall *entry)
{
    if (*count >= SIZE_MAX / sizeof(**list))
        return false;
    if (!*count || !(*count & (*count - 1))) {
        size_t capacity = *count ? *count * 2 : 1;
        if (capacity > SIZE_MAX / sizeof(**list))
            return false;
        PausedInstall *grown = realloc(*list, capacity * sizeof(**list));
        if (!grown)
            return false;
        *list = grown;
    }
    (*list)[(*count)++] = *entry;
    return true;
}

static int oldest_first(const void *a, const void *b)
{
    const PausedInstall *left = a, *right = b;
    if (left->age != right->age)
        return left->age < right->age ? -1 : 1;
    int order = strcmp(left->title, right->title);
    if (order)
        return order;
    order = strcmp(left->name, right->name);
    return order ? order : (left->kind > right->kind) - (left->kind < right->kind);
}

bool paused_cache_list(const GodDrive *drive, const char *exclude, uint64_t block,
                       PausedInstall **list, size_t *count)
{
    *list = NULL;
    *count = 0;
    if (!god_paused_collect(drive, exclude, block, list, count) ||
        !arcade_paused_collect(drive, exclude, block, list, count)) {
        free(*list);
        *list = NULL;
        *count = 0;
        return false;
    }
    if (*count)
        qsort(*list, *count, sizeof(**list), oldest_first);
    return true;
}

bool paused_cache_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block)
{
    if (entry->kind == PAUSED_GOD)
        return god_paused_remove(drive, entry, block);
    if (entry->kind == PAUSED_ARCADE)
        return arcade_paused_remove(drive, entry, block);
    return false;
}
