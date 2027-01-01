#ifndef TATER_XBOX_PRESENCE_H
#define TATER_XBOX_PRESENCE_H

#include <stdbool.h>

bool xbox_presence_available(void);
bool xbox_presence_installed(void);
const char *xbox_presence_status(void);
const char *xbox_presence_set(bool enable);
void xbox_presence_refresh(void);
void xbox_presence_launch(const char *id, const char *title, const char *system,
                          const char *xbe, const char *rom);
void xbox_presence_stop(void);
void xbox_presence_sync_offline(void);
void xbox_presence_finish_offline(void);
void xbox_presence_cancel_launch(void);

#endif
