#ifndef RETRO360_GUIDE_HOOK_H
#define RETRO360_GUIDE_HOOK_H

enum { GUIDE_ACTION_NONE, GUIDE_ACTION_HOME, GUIDE_ACTION_FILES, GUIDE_ACTION_LAUNCH_FILE,
       GUIDE_ACTION_PLAY_GAME };

// Called by the game activity plugin's system thread.
void guide_hook_poll(void);
unsigned guide_hook_take_action(char *path, unsigned capacity);

#endif
