#ifndef PLAYER_H
#define PLAYER_H

#include <stdbool.h>
#include "esp_err.h"
#include "playlist.h"

extern playlist_operator_handle_t sdcard_list_handle;

void player_init(void);

void player_play(void);

void player_next(void);

void player_prev(void);

void player_toggle_pause(void);

void player_stop(void);

bool is_player_active(void);

bool player_is_paused(void);

bool player_is_playing(void);

void player_volume_up(void);

void player_volume_down(void);

int player_get_volume(void);

void player_set_position_ms(int pos_ms);

// Cached playback values, updated by play_task. Safe to read from any task.
int player_get_time_ms(void);
int player_get_duration_ms(void);
int player_get_url_id(void);
int player_get_url_num(void);
#endif
