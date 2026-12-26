#ifndef UI_PLAYER_H
#define UI_PLAYER_H

#include <stdbool.h>

typedef enum {
    UI_PLAYER_STOPPED,
    UI_PLAYER_PLAYING,
    UI_PLAYER_PAUSED,
} ui_player_state_t;

void ui_player_init(void);
void ui_player_open(void);
void ui_player_back(void);
void ui_player_set_track_url(const char *url);
void ui_player_set_state(ui_player_state_t state);
void ui_player_set_volume(int vol);
bool ui_press_wakes_screen(void);

#endif
