#ifndef TATER_XBOX360_MENU_SOUND_H
#define TATER_XBOX360_MENU_SOUND_H

enum { MENU_SOUND_MOVE, MENU_SOUND_SELECT, MENU_SOUND_BACK, MENU_SOUND_PAGE };

void menu_sound_play(unsigned pack, unsigned cue);
void menu_sound_stop(void);

#endif
