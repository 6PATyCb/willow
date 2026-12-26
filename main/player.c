#include "player.h"
#include "argtable3/argtable3.h"
#include "audio.h"
#include "board.h"
#include "config.h"
#include "display.h"
#include "driver/gpio.h"
#include "esp_console.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "i18n.h"
#include "lvgl.h"
#include "sdcard_list.h"
#include "sdcard_scan.h"
#include "slvgl.h"
#include "system.h"
#include "timer.h"
#include "ui_player.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "WILLOW/PLAYER";

#define VOLUME_STEP (5)

// async playback notes (precompiled esp_audio v1.8.0):
// - esp_audio_play() takes ownership of the uri string, the pos argument is
//   ignored by this pipeline - seek after the pipeline reaches RUNNING
// - esp_audio_resume() is broken, "pause" = stop + remember position,
//   "resume" = play from 0 + seek to the remembered position

struct play_data {
    char *audio_url;
    bool backlight;
    bool backlight_max;
    volatile bool cancel;
    volatile bool paused;       // desired pause state, set from other tasks
    bool paused_applied;        // pause state last applied, play_task only
    volatile int skip;          // +1 next track, -1 previous track
    volatile int volume_req;    // >= 0: apply this volume, play_task only
    volatile int seek_req_ms;   // >= 0: seek to this position, play_task only
    int resume_pos;             // ms to seek to after play starts, play_task only
    int volume;
};

playlist_operator_handle_t sdcard_list_handle = NULL;
static volatile struct play_data *p_play_active;

// Values cached by play_task for the UI timer. esp_audio and the playlist
// operator are NOT thread-safe, so they are only touched from play_task and
// other tasks read these cached copies instead.
static volatile int s_time_ms = 0;
static volatile int s_dur_ms = 0;
static volatile int s_url_id = -1;
static volatile int s_url_num = 0;
static volatile bool s_playing = false;
static int s_volume = 60;

// owned copy of the current track url for the UI when no play_task is running
static char *pd_last_url = NULL;

static void sdcard_url_save_cb(void *user_data, char *url)
{
    playlist_operator_handle_t sdcard_handle = (playlist_operator_handle_t)user_data;
    esp_err_t ret = sdcard_list_save(sdcard_handle, url);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Fail to save sdcard url to sdcard playlist");
    }
}

static void refresh_playlist_info(void)
{
    if (sdcard_list_handle == NULL) {
        return;
    }
    s_url_id = sdcard_list_get_url_id(sdcard_list_handle);
    s_url_num = sdcard_list_get_url_num(sdcard_list_handle);
}

static void pd_audio_url_copy(const char *url)
{
    char *copy = strndup(url, strlen(url));
    if (copy == NULL) {
        return;
    }
    free(pd_last_url);
    pd_last_url = copy;
    ui_player_set_track_url(pd_last_url);
}

// start playback from the beginning; PA must be handled by the caller
// (esp_audio takes ownership of the uri string it is given)
static esp_err_t play_uri_base(const char *url)
{
    char *uri = strndup(url, strlen(url));
    if (uri == NULL) {
        ESP_LOGE(TAG, "Fail to allocate uri");
        return ESP_FAIL;
    }
    esp_err_t ret = esp_audio_play(hdl_ea, AUDIO_CODEC_TYPE_DECODER, uri, 0);
    s_playing = (ret == ESP_OK);
    return ret;
}

// start playback and, if pos > 0, seek to it once the pipeline is RUNNING;
// the PA is enabled only after the seek lands, so the head of the track is
// not audible while the pipeline catches up
static esp_err_t play_uri(const char *url, int pos)
{
    const bool seek_needed = pos > 0;
    if (!seek_needed) {
        gpio_set_level(get_pa_enable_gpio(), 1);
    }
    esp_err_t ret = play_uri_base(url);
    if (ret != ESP_OK) {
        return ret;
    }
    if (seek_needed) {
        int wait = 0;
        while (wait < 3000) {
            vTaskDelay(100 / portTICK_PERIOD_MS);
            esp_audio_state_t st = { 0 };
            if (esp_audio_state_get(hdl_ea, &st) == ESP_OK && st.status == AUDIO_STATUS_RUNNING) {
                break;
            }
            wait += 100;
        }
        if (esp_audio_seek(hdl_ea, pos) != ESP_OK) {
            esp_audio_seek(hdl_ea, pos / 1000); // unit fallback: seconds
        }
        s_time_ms = pos;
        gpio_set_level(get_pa_enable_gpio(), 1);
    }
    return ESP_OK;
}

static void play_task(void *data)
{
    esp_err_t ret;
    struct play_data *pd = (struct play_data *)data;

    if (!pd || pd->audio_url == NULL) {
        ESP_LOGW(TAG, "play_task called with empty data");
        goto out;
    }

    pd->paused_applied = false;

    volume_set(pd->volume);
    refresh_playlist_info();

    while (!pd->cancel) {
        s_time_ms = 0;
        s_dur_ms = 0;
        ui_player_set_track_url(pd->audio_url);

        reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), true);
        display_set_backlight(pd->backlight, pd->backlight_max);

        ret = play_uri(pd->audio_url, pd->resume_pos);
        pd->resume_pos = 0;
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Fail to esp_audio_play: %s", esp_err_to_name(ret));
            vTaskDelay(500 / portTICK_PERIOD_MS);
            // skip to the next track instead of killing the player
            if (pd->skip == 0) {
                pd->skip = 1;
            }
        } else {
            esp_audio_vol_set(hdl_ea, pd->volume);
            ui_player_set_state(UI_PLAYER_PLAYING);
        }

        // Poll until this track finishes. This loop is the only place that
        // touches esp_audio while playback runs.
        int not_running = 0;
        bool track_done = false;
        while (!track_done) {
            vTaskDelay(200 / portTICK_PERIOD_MS);

            if (pd->cancel) {
                if (!pd->paused_applied) {
                    esp_audio_stop(hdl_ea, TERMINATION_TYPE_NOW);
                }
                break;
            }

            if (pd->skip != 0) {
                pd->resume_pos = 0;
                esp_audio_stop(hdl_ea, TERMINATION_TYPE_NOW);
                track_done = true;
                break;
            }

            if (pd->volume_req >= 0) {
                int vol = pd->volume_req;
                pd->volume_req = -1;
                volume_set(vol);
                ret = esp_audio_vol_set(hdl_ea, vol);
                if (ret != ESP_OK && !pd->paused_applied) {
                    ESP_LOGE(TAG, "Fail to esp_audio_vol_set: %s", esp_err_to_name(ret));
                }
            }

            if (pd->seek_req_ms >= 0) {
                int pos = pd->seek_req_ms;
                pd->seek_req_ms = -1;
                if (pd->paused_applied) {
                    // pipeline is stopped while paused: just move the resume point
                    pd->resume_pos = pos;
                    s_time_ms = pos;
                } else {
                    ret = esp_audio_seek(hdl_ea, pos);
                    if (ret != ESP_OK) {
                        ret = esp_audio_seek(hdl_ea, pos / 1000);
                    }
                    if (ret != ESP_OK) {
                        ESP_LOGE(TAG, "Fail to esp_audio_seek: %s", esp_err_to_name(ret));
                    } else {
                        s_time_ms = pos;
                    }
                }
            }

            if (pd->paused != pd->paused_applied) {
                if (pd->paused) {
                    // "pause": remember the position and stop the pipeline
                    int t = 0;
                    esp_audio_time_get(hdl_ea, &t);
                    pd->resume_pos = t;
                    s_time_ms = t;
                    esp_audio_stop(hdl_ea, TERMINATION_TYPE_NOW);
                    pd->paused_applied = true;
                    s_playing = false;
                    ui_player_set_state(UI_PLAYER_PAUSED);
                } else {
                    // "resume": replay from the saved position
                    ret = play_uri(pd->audio_url, pd->resume_pos);
                    pd->resume_pos = 0;
                    if (ret == ESP_OK) {
                        pd->paused_applied = false;
                        esp_audio_vol_set(hdl_ea, pd->volume);
                        ui_player_set_state(UI_PLAYER_PLAYING);
                    } else {
                        ESP_LOGE(TAG, "Fail to resume playback: %s", esp_err_to_name(ret));
                    }
                }
                continue;
            }

            esp_audio_state_t st = { 0 };
            ret = esp_audio_state_get(hdl_ea, &st);
            if (ret != ESP_OK) {
                continue;
            }

            if (st.status == AUDIO_STATUS_RUNNING) {
                not_running = 0;
                gpio_set_level(get_pa_enable_gpio(), 1);
                int t = 0;
                int d = 0;
                esp_audio_time_get(hdl_ea, &t);
                esp_audio_duration_get(hdl_ea, &d);
                s_time_ms = t;
                s_dur_ms = d;
            } else if (st.status == AUDIO_STATUS_ERROR) {
                ESP_LOGE(TAG, "esp_audio reported an error, skipping track");
                track_done = true;
            } else if (pd->paused_applied) {
                // STOPPED by our pause: hold here until resumed, do not advance
                not_running = 0;
            } else {
                // STOPPED right after play or UNKNOWN/slow decoder start:
                // allow a few seconds of grace before declaring the track dead
                if (++not_running > 25) {
                    ESP_LOGE(TAG, "esp_audio never started playing, skipping track");
                    track_done = true;
                }
            }
        }

        if (pd->cancel) {
            break;
        }

        // track finished or was skipped: advance the playlist
        char *next_url = NULL;
        if (pd->skip < 0) {
            ret = sdcard_list_prev(sdcard_list_handle, 1, &next_url);
        } else {
            ret = sdcard_list_next(sdcard_list_handle, 1, &next_url);
        }
        pd->skip = 0;
        if (ret != ESP_OK || next_url == NULL) {
            ESP_LOGE(TAG, "Fail to get next url from sdcard playlist: %s", esp_err_to_name(ret));
            break;
        }

        // IMPORTANT: next_url points to the playlist operator's internal
        // buffer (playlist->cur_url), which the operator frees/replaces on
        // the next navigation call - never free it here, copy instead.
        char *old_url = pd->audio_url;
        pd->audio_url = strndup(next_url, strlen(next_url));
        if (pd->audio_url == NULL) {
            pd->audio_url = old_url;
            ESP_LOGE(TAG, "Fail to allocate track url");
            break;
        }
        free(old_url);
        refresh_playlist_info();
    }

    gpio_set_level(get_pa_enable_gpio(), 0);
    volume_set(-1);
    s_playing = false;
    ui_player_set_state(UI_PLAYER_STOPPED);

out:
    if (pd != NULL) {
        free(pd->audio_url);
    }
    free(pd);
    p_play_active = NULL;
    s_playing = false;
    vTaskDelete(NULL);
}

// there is no play_task running at this point (see player_play), so the
// current track url lives in pd_last_url (see pd_audio_url_copy)

void player_init(void)
{
    if (!sd_card_inited) {
        ESP_LOGE(TAG, "sd card was not inited");
        return;
    }

    if (sdcard_list_handle != NULL) {
        ESP_LOGW(TAG, "player_init already inited");
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        lv_label_set_text(lbl_btn_player, LV_SYMBOL_WARNING LV_SYMBOL_AUDIO);
        lvgl_port_unlock();
    }

    esp_err_t err = sdcard_list_create(&sdcard_list_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Fail to sdcard_list_create: %s", esp_err_to_name(err));
        return;
    }

    ESP_ERROR_CHECK(
        sdcard_scan(sdcard_url_save_cb, "/sdcard", 1, (const char *[]){"mp3", "wav"}, 2, sdcard_list_handle));
    err = sdcard_list_show(sdcard_list_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Fail to sdcard_list_show: %s", esp_err_to_name(err));
        return;
    }

    char *audio_url = NULL;
    err = sdcard_list_current(sdcard_list_handle, &audio_url);
    if (err == ESP_OK && audio_url != NULL) {
        // audio_url points to the playlist operator's internal buffer, it is
        // freed/replaced by the operator on the next navigation call, so make
        // an owned copy instead of taking ownership
        pd_audio_url_copy(audio_url);
    } else {
        ESP_LOGE(TAG, "Fail to sdcard_list_current: %s", esp_err_to_name(err));
    }
    refresh_playlist_info();

    s_volume = config_get_int("speaker_volume", 60);
    ui_player_set_volume(s_volume);

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        lv_label_set_text(lbl_btn_player, LV_SYMBOL_AUDIO);
        lvgl_port_unlock();
    }
}

void player_play(void)
{
    if (!sd_card_inited || sdcard_list_handle == NULL) {
        ESP_LOGE(TAG, "sd card was not inited");
        return;
    }

    if (hdl_ea == NULL) {
        ESP_LOGE(TAG, "audio subsystem not initialized yet, try again later");
        return;
    }

    if (p_play_active != NULL) {
        // already playing: act as "next track"
        player_next();
        return;
    }

    struct play_data *pd = (struct play_data *)calloc(1, sizeof(struct play_data));
    if (pd == NULL) {
        return;
    }

    char *audio_url = NULL;
    esp_err_t err = sdcard_list_current(sdcard_list_handle, &audio_url);
    if (err == ESP_OK && audio_url != NULL) {
        // audio_url points to the playlist operator's internal buffer, it is
        // freed/replaced by the operator on the next navigation call, so make
        // an owned copy instead of taking ownership
        pd->audio_url = strndup(audio_url, strlen(audio_url));
        if (pd->audio_url == NULL) {
            ESP_LOGE(TAG, "Fail to allocate track url");
            free(pd);
            return;
        }
    } else {
        ESP_LOGE(TAG, "Fail to sdcard_list_current: %s", esp_err_to_name(err));
        free(pd);
        return;
    }

    pd->backlight = true;
    pd->backlight_max = true;
    pd->volume = s_volume;
    pd->volume_req = -1;
    pd->seek_req_ms = -1;
    pd->resume_pos = 0;

    // publish before creating the task, otherwise a second play request that
    // arrives before play_task runs would start a second play_task
    p_play_active = pd;
    if (xTaskCreatePinnedToCore(&play_task, "play_task", 4096, pd, 4, NULL, 0) != pdPASS) {
        p_play_active = NULL;
        free(pd->audio_url);
        free(pd);
        ESP_LOGE(TAG, "Fail to create play_task");
        return;
    }
}

void player_next(void)
{
    volatile struct play_data *pd = p_play_active;
    if (pd == NULL) {
        player_play();
        return;
    }

    pd->skip = 1;
    pd->paused = false;
    ui_player_set_state(UI_PLAYER_PLAYING);
}

void player_prev(void)
{
    volatile struct play_data *pd = p_play_active;
    if (pd == NULL) {
        // not playing: just select the previous track without starting playback
        if (!sd_card_inited || sdcard_list_handle == NULL) {
            ESP_LOGE(TAG, "sd card was not inited");
            return;
        }
        char *audio_url = NULL;
        esp_err_t err = sdcard_list_prev(sdcard_list_handle, 1, &audio_url);
        if (err == ESP_OK && audio_url != NULL) {
            // playlist operator owns this buffer - do not free it
            pd_audio_url_copy(audio_url);
        } else {
            ESP_LOGE(TAG, "Fail to sdcard_list_prev: %s", esp_err_to_name(err));
        }
        refresh_playlist_info();
        return;
    }

    pd->skip = -1;
    pd->paused = false;
    ui_player_set_state(UI_PLAYER_PLAYING);
}

void player_toggle_pause(void)
{
    volatile struct play_data *pd = p_play_active;
    if (pd == NULL) {
        player_play();
        return;
    }

    pd->paused = !pd->paused;
    // optimistic UI update, play_task applies it to esp_audio and confirms
    ui_player_set_state(pd->paused ? UI_PLAYER_PAUSED : UI_PLAYER_PLAYING);
}

void player_stop(void)
{
    volatile struct play_data *pd = p_play_active;
    if (pd != NULL) {
        pd->cancel = true;
        pd->paused = false;
        if (!pd->paused_applied) {
            esp_audio_stop(hdl_ea, TERMINATION_TYPE_NOW);
        }
    }
}

static void volume_change(int delta)
{
    s_volume += delta;
    if (s_volume < 0) {
        s_volume = 0;
    } else if (s_volume > 100) {
        s_volume = 100;
    }

    volatile struct play_data *pd = p_play_active;
    if (pd != NULL) {
        pd->volume_req = s_volume;
    }
    ui_player_set_volume(s_volume);
}

void player_volume_up(void)
{
    volume_change(VOLUME_STEP);
}

void player_volume_down(void)
{
    volume_change(-VOLUME_STEP);
}

int player_get_volume(void)
{
    return s_volume;
}

void player_set_position_ms(int pos_ms)
{
    volatile struct play_data *pd = p_play_active;
    if (pd != NULL && pos_ms >= 0) {
        pd->seek_req_ms = pos_ms;
    }
}

bool is_player_active(void)
{
    return p_play_active != NULL;
}

bool player_is_paused(void)
{
    volatile struct play_data *pd = p_play_active;
    return pd != NULL && pd->paused;
}

// true only while the audio pipeline is actually playing (not paused/stopped)
bool player_is_playing(void)
{
    return is_player_active() && s_playing && !player_is_paused();
}

int player_get_time_ms(void)
{
    return s_time_ms;
}

int player_get_duration_ms(void)
{
    return s_dur_ms;
}

int player_get_url_id(void)
{
    return s_url_id;
}

int player_get_url_num(void)
{
    return s_url_num;
}
