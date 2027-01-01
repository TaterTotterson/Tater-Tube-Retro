#ifndef TATER_OFFLINE_H
#define TATER_OFFLINE_H

#include "catalog.h"
#include <stdint.h>

enum { OFFLINE_MAX_ITEMS = 96 };
typedef struct {
    char type; /* M: local movie/episode, G: native game, A: arcade, R: ROM */
    char title[128];
    char id[65];
    char system[24];
    char metadata[2500]; /* trusted local-media playstate prefix */
    uint64_t bytes;
    bool complete;
} OfflineItem;

typedef struct {
    OfflineItem items[OFFLINE_MAX_ITEMS];
    unsigned count;
} OfflineList;

bool offline_load(const char *path, OfflineList *list);
bool offline_save(const char *path, const OfflineList *list);
bool offline_toggle(const char *path, OfflineList *list, const Row *row);
bool offline_selected(const OfflineList *list, const Row *row);
bool offline_chosen(const OfflineItem *item);
bool offline_record_rom(const char *path, OfflineList *list, const Row *row,
                        const char *local_path);
bool offline_clear(const char *path, const char *media_directory, OfflineList *list);
bool offline_media_path(const char *media_directory, const OfflineItem *item,
                        char *path, size_t size);
bool offline_media_ready(const char *media_directory, const OfflineItem *item);
bool offline_media_kind(const OfflineItem *item, const char *kind);
bool offline_media_folder(const OfflineItem *item, unsigned level, char *out, size_t size);
typedef bool (*OfflineEventSender)(const char *body);
bool offline_event_path(const char *prefix, const char *address, const char *token,
                        char *path, size_t capacity);
bool offline_event_append(const char *path, const char *body);
unsigned offline_event_flush(const char *path, OfflineEventSender sender, unsigned limit);
const char *offline_download_video(const char *address, const char *token,
                                   const char *profile, const char *media_directory,
                                   OfflineItem *item, Response *response, Progress progress,
                                   bool (*make_space)(uint64_t bytes));

#endif
