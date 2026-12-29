#ifndef TATER_XBOX_MENU_REPEAT_H
#define TATER_XBOX_MENU_REPEAT_H

#include <stdbool.h>
#include <stdint.h>

enum { FAST_PAGE_DELAY_MS = 180, FAST_PAGE_REPEAT_MS = 75 };

typedef struct {
    uint32_t direction, next;
} MenuRepeat;

static inline bool menu_repeat(MenuRepeat *state, uint32_t direction, uint32_t now,
                               unsigned delay, unsigned interval)
{
    if (direction != state->direction) {
        state->direction = direction;
        state->next = now + delay;
        return direction != 0;
    }
    if (!direction || (int32_t)(now - state->next) < 0)
        return false;
    state->next = now + interval;
    return true;
}

#endif
