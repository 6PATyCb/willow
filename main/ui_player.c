#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "audio.h"
#include "i18n.h"
#include "player.h"
#include "slvgl.h"
#include "display.h"
#include "timer.h"
#include "config.h"
#include "ui_player.h"
#include <stdio.h>
#include <string.h>
#include <lvgl.h>

static const char *TAG = "WILLOW/UI_PLAYER";

// Willow color scheme (see ui.c)
#define COLOR_WILLOW_BG 0x583759
#define COLOR_WILLOW_ACCENT 0xfbe870

// Layout offsets for the round 480x480 display; all widgets are aligned LV_ALIGN_TOP_MID.
// NOTE: dx is an offset from the screen center (240), not an absolute coordinate.
#define OFFSET_BACK_X (-55)
#define OFFSET_BACK_Y (27)
#define OFFSET_COUNT_Y (35)
#define OFFSET_TRACK_Y (85)
#define OFFSET_BAR_X (0)
#define OFFSET_BAR_Y (155)
#define OFFSET_TIME_Y (175)
#define BTN_SIZE (54)
#define VOL_BTN_SIZE (44)
#define OFFSET_BTNS_Y (215)
#define OFFSET_VOL_X (75)
#define OFFSET_VOL_Y (282)
#define OFFSET_BTN_PREV_X (-130)
#define OFFSET_BTN_PLAY_X (-44)
#define OFFSET_BTN_STOP_X (42)
#define OFFSET_BTN_NEXT_X (128)
#define TRACK_NAME_MAX (64)

static lv_obj_t *scr_main = NULL;
static lv_obj_t *scr_player = NULL;
static lv_obj_t *btn_back = NULL;
static lv_obj_t *btn_prev = NULL;
static lv_obj_t *btn_playpause = NULL;
static lv_obj_t *btn_stop = NULL;
static lv_obj_t *btn_next = NULL;
static lv_obj_t *btn_voldown = NULL;
static lv_obj_t *btn_volup = NULL;
static lv_obj_t *lbl_back = NULL;
static lv_obj_t *lbl_prev = NULL;
static lv_obj_t *lbl_playpause = NULL;
static lv_obj_t *lbl_stop = NULL;
static lv_obj_t *lbl_next = NULL;
static lv_obj_t *lbl_voldown = NULL;
static lv_obj_t *lbl_volup = NULL;
static lv_obj_t *lbl_vol = NULL;
static lv_obj_t *lbl_track = NULL;
static lv_obj_t *lbl_count = NULL;
static lv_obj_t *lbl_time = NULL;
static lv_obj_t *btn_lock = NULL;
static lv_obj_t *lbl_lock = NULL;
static lv_obj_t *bar_progress = NULL;
static lv_timer_t *hdl_timer_player = NULL;

static void format_time(char *buf, const size_t len, const int ms)
{
    const int total_s = ms / 1000;
    snprintf(buf, len, "%d:%02d", total_s / 60, total_s % 60);
}

// When the LCD is off, the first touch only wakes the backlight - widget
// actions are ignored until the screen is lit.
static bool press_wakes_screen(void)
{
    if (display_is_backlight_on()) {
        return false;
    }
    display_set_backlight(true, false);
    reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), true);
    return true;
}

static void cb_btn_back(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_back pressed");
    ui_player_back();
}

static void cb_btn_player_open(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_player pressed");
    ui_player_open();
}

static void cb_btn_prev(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_prev pressed");
    player_prev();
}

static void cb_btn_playpause(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_playpause pressed");
    player_toggle_pause();
}

static void cb_btn_stop(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_stop pressed");
    player_stop();
}

static void cb_btn_next(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_next pressed");
    player_next();
}

// refresh the backlight lock button visuals (player screen icon + highlight)
static void update_backlight_lock_ui(void)
{
    const bool lock = display_is_backlight_locked();
    if (lbl_lock != NULL) {
        lv_label_set_text(lbl_lock, lock ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
    }
    if (btn_lock != NULL) {
        lv_obj_set_style_bg_opa(btn_lock, lock ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(btn_lock, lv_color_hex(COLOR_WILLOW_ACCENT), LV_PART_MAIN);
        lv_obj_set_style_text_color(btn_lock, lv_color_hex(lock ? 0x000000 : 0xffffff), LV_PART_MAIN);
    }
}

static void cb_btn_lock(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    const bool lock = !display_is_backlight_locked();
    display_set_backlight_lock(lock);
    update_backlight_lock_ui();
    ESP_LOGI(TAG, "backlight lock %s", lock ? "enabled" : "disabled");
}

static void cb_btn_voldown(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_voldown pressed");
    player_volume_down();
}

static void cb_btn_volup(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_volup pressed");
    player_volume_up();
}

// pressing a widget pauses the display timer (see press_wakes_screen), on
// release the screen timeout countdown restarts
static void cb_widget_released(lv_event_t *ev)
{
    reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), false);
}

static void cb_bar_seek(lv_event_t *ev)
{
    if (press_wakes_screen()) {
        return;
    }
    lv_obj_t *bar = lv_event_get_target(ev);
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL || bar == NULL) {
        return;
    }
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_area_t coords;
    lv_obj_get_coords(bar, &coords);
    const int width = coords.x2 - coords.x1;
    if (width <= 0) {
        return;
    }
    int rel = pt.x - coords.x1;
    if (rel < 0) {
        rel = 0;
    } else if (rel > width) {
        rel = width;
    }
    const int percent = rel * 100 / width;
    const int duration_ms = player_get_duration_ms();
    if (duration_ms <= 0) {
        reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), false);
        return;
    }
    const int pos_ms = (int)((int64_t)duration_ms * percent / 100);
    player_set_position_ms(pos_ms);
    lv_bar_set_value(bar, percent, LV_ANIM_OFF);
    reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), false);
}

static void cb_timer_player(lv_timer_t *timer)
{
    if (scr_player == NULL || lv_scr_act() != scr_player) {
        return;
    }

    // track counter "N/M" (cached by play_task, see player.c)
    const int url_id = player_get_url_id();
    const int url_num = player_get_url_num();
    if (url_id >= 0 && url_num > 0) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d/%d", url_id + 1, url_num);
        lv_label_set_text(lbl_count, buf);
    }

    if (!is_player_active() || player_is_paused()) {
        return;
    }

    const int time_ms = player_get_time_ms();
    const int duration_ms = player_get_duration_ms();
    if (duration_ms > 0) {
        int pos = time_ms * 100 / duration_ms;
        if (pos < 0) {
            pos = 0;
        } else if (pos > 100) {
            pos = 100;
        }
        lv_bar_set_value(bar_progress, pos, LV_ANIM_OFF);
    }

    char buf_time[12];
    char buf_dur[12];
    format_time(buf_time, sizeof(buf_time), time_ms);
    format_time(buf_dur, sizeof(buf_dur), duration_ms);
    char buf[32];
    snprintf(buf, sizeof(buf), "%s / %s", buf_time, buf_dur);
    lv_label_set_text(lbl_time, buf);
}

void ui_player_set_track_url(const char *url)
{
    if (lbl_track == NULL || url == NULL) {
        return;
    }

    char name[TRACK_NAME_MAX];
    const char *fname = strrchr(url, '/');
    fname = fname != NULL ? fname + 1 : url;
    snprintf(name, sizeof(name), "%s", fname);
    // cut the extension, keep hidden-file names like ".dotfile" intact
    char *dot = strrchr(name, '.');
    if (dot != NULL && dot != name) {
        *dot = '\0';
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        lv_label_set_text(lbl_track, name);
        lv_bar_set_value(bar_progress, 0, LV_ANIM_OFF);
        lv_label_set_text(lbl_time, "0:00 / 0:00");
        lvgl_port_unlock();
    }
}

void ui_player_set_state(const ui_player_state_t state)
{
    if (lbl_playpause == NULL) {
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        if (state == UI_PLAYER_PLAYING) {
            lv_label_set_text(lbl_playpause, LV_SYMBOL_PAUSE);
        } else {
            // paused or stopped: next press starts playback
            lv_label_set_text(lbl_playpause, LV_SYMBOL_PLAY);
        }
        // main screen hint: the wake word is suppressed while music is
        // playing, so show that Alexa won't respond; restore the wake hint
        // once playback stops or is paused (wake word works again)
        if (lbl_ln3 != NULL) {
            if (state == UI_PLAYER_PLAYING) {
                lv_label_set_text(lbl_ln3, localize_text("Alexa unavailable (music playing)"));
                lv_obj_clear_flag(lbl_ln3, LV_OBJ_FLAG_HIDDEN);
            } else if (wake_hint[0] != '\0') {
                lv_label_set_text(lbl_ln3, wake_hint);
            }
        }
        // stopped keeps the track title, counter, time and bar frozen at
        // their last values, like a normal player; a new play resets them
        // via ui_player_set_track_url
        lvgl_port_unlock();
    }
}

void ui_player_set_volume(const int vol)
{
    if (lbl_vol == NULL) {
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        lv_label_set_text_fmt(lbl_vol, "%d%%", vol);
        lvgl_port_unlock();
    }
}

bool ui_press_wakes_screen(void)
{
    return press_wakes_screen();
}

void ui_player_open(void)
{
    if (scr_player == NULL) {
        ESP_LOGW(TAG, "player screen not initialized");
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        if (lv_scr_act() != scr_player) {
            lv_scr_load_anim(scr_player, LV_SCR_LOAD_ANIM_FADE_IN, 300, 0, false);
        }
        lvgl_port_unlock();
    }
}

void ui_player_back(void)
{
    if (scr_main == NULL) {
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        if (lv_scr_act() != scr_main) {
            lv_scr_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_OUT, 300, 0, false);
        }
        lvgl_port_unlock();
    }
}

void ui_player_init(void)
{
    if (ld == NULL) {
        ESP_LOGW(TAG, "display not initialized, skipping player UI");
        return;
    }

    scr_main = lv_scr_act();

    if (!lvgl_port_lock(lvgl_lock_timeout)) {
        return;
    }

    scr_player = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_player, lv_color_hex(COLOR_WILLOW_BG), LV_PART_MAIN);
    lv_obj_set_style_text_color(scr_player, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_player, cb_scr, LV_EVENT_ALL, NULL);

    // back button (top row, left of the track counter)
    btn_back = lv_btn_create(scr_player);
    lv_obj_set_size(btn_back, 40, 40);
    lv_obj_align(btn_back, LV_ALIGN_TOP_MID, OFFSET_BACK_X, OFFSET_BACK_Y);
    lv_obj_set_style_bg_opa(btn_back, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_back, 0, LV_PART_MAIN);
    lbl_back = lv_label_create(btn_back);
    lv_label_set_text(lbl_back, LV_SYMBOL_LEFT);
    lv_obj_center(lbl_back);
    lv_obj_add_event_cb(btn_back, cb_btn_back, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_back, cb_widget_released, LV_EVENT_RELEASED, NULL);

    // track counter "N/M"
    lbl_count = lv_label_create(scr_player);
    lv_label_set_text(lbl_count, "0/0");
    lv_obj_align(lbl_count, LV_ALIGN_TOP_MID, 0, OFFSET_COUNT_Y);

    // backlight lock (right of the counter): when on, the display timeout
    // never turns the backlight off, handy to keep an eye on the player
    btn_lock = lv_btn_create(scr_player);
    lv_obj_set_size(btn_lock, 40, 40);
    lv_obj_align(btn_lock, LV_ALIGN_TOP_MID, -OFFSET_BACK_X, OFFSET_BACK_Y);
    lv_obj_set_style_bg_opa(btn_lock, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_lock, 0, LV_PART_MAIN);
    lbl_lock = lv_label_create(btn_lock);
    lv_label_set_text(lbl_lock, LV_SYMBOL_EYE_CLOSE);
    lv_obj_center(lbl_lock);
    lv_obj_add_event_cb(btn_lock, cb_btn_lock, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_lock, cb_widget_released, LV_EVENT_RELEASED, NULL);
    update_backlight_lock_ui();

    // track title
    lbl_track = lv_label_create(scr_player);
    lv_label_set_text(lbl_track, "Player");
    lv_label_set_long_mode(lbl_track, LV_LABEL_LONG_SCROLL);
    lv_obj_set_width(lbl_track, 320);
    lv_obj_set_style_text_align(lbl_track, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl_track, LV_ALIGN_TOP_MID, 0, OFFSET_TRACK_Y);

    // progress bar (tap on it to seek)
    bar_progress = lv_bar_create(scr_player);
    lv_obj_set_size(bar_progress, 280, 12);
    lv_obj_align(bar_progress, LV_ALIGN_TOP_MID, OFFSET_BAR_X, OFFSET_BAR_Y);
    lv_bar_set_range(bar_progress, 0, 100);
    lv_bar_set_value(bar_progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(bar_progress, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_progress, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_progress, lv_color_hex(COLOR_WILLOW_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar_progress, 6, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_progress, 6, LV_PART_INDICATOR);
    lv_obj_add_flag(bar_progress, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(bar_progress, 15);
    lv_obj_add_event_cb(bar_progress, cb_bar_seek, LV_EVENT_RELEASED, NULL);

    // time "current / duration"
    lbl_time = lv_label_create(scr_player);
    lv_label_set_text(lbl_time, "0:00 / 0:00");
    lv_obj_align(lbl_time, LV_ALIGN_TOP_MID, 0, OFFSET_TIME_Y);

    // transport buttons: prev / play-pause / stop / next
    btn_prev = lv_btn_create(scr_player);
    btn_playpause = lv_btn_create(scr_player);
    btn_stop = lv_btn_create(scr_player);
    btn_next = lv_btn_create(scr_player);
    lbl_prev = lv_label_create(btn_prev);
    lbl_playpause = lv_label_create(btn_playpause);
    lbl_stop = lv_label_create(btn_stop);
    lbl_next = lv_label_create(btn_next);
    lv_label_set_text(lbl_prev, LV_SYMBOL_PREV);
    lv_label_set_text(lbl_playpause, LV_SYMBOL_PLAY);
    lv_label_set_text(lbl_stop, LV_SYMBOL_STOP);
    lv_label_set_text(lbl_next, LV_SYMBOL_NEXT);
    lv_obj_center(lbl_prev);
    lv_obj_center(lbl_playpause);
    lv_obj_center(lbl_stop);
    lv_obj_center(lbl_next);

    lv_obj_t *btns[] = { btn_prev, btn_playpause, btn_stop, btn_next };
    const int offsets_x[] = { OFFSET_BTN_PREV_X, OFFSET_BTN_PLAY_X, OFFSET_BTN_STOP_X, OFFSET_BTN_NEXT_X };
    for (int i = 0; i < 4; i++) {
        lv_obj_set_size(btns[i], BTN_SIZE, BTN_SIZE);
        lv_obj_align(btns[i], LV_ALIGN_TOP_MID, offsets_x[i], OFFSET_BTNS_Y);
        lv_obj_set_style_bg_color(btns[i], lv_color_hex(COLOR_WILLOW_ACCENT), LV_PART_MAIN);
        lv_obj_set_style_text_color(btns[i], lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(btns[i], 0, LV_PART_MAIN);
    }
    lv_obj_add_event_cb(btn_prev, cb_btn_prev, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_prev, cb_widget_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(btn_playpause, cb_btn_playpause, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_playpause, cb_widget_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(btn_stop, cb_btn_stop, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_stop, cb_widget_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(btn_next, cb_btn_next, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_next, cb_widget_released, LV_EVENT_RELEASED, NULL);

    // volume buttons and current volume label
    btn_voldown = lv_btn_create(scr_player);
    btn_volup = lv_btn_create(scr_player);
    lbl_voldown = lv_label_create(btn_voldown);
    lbl_volup = lv_label_create(btn_volup);
    lbl_vol = lv_label_create(scr_player);
    lv_label_set_text(lbl_voldown, LV_SYMBOL_VOLUME_MID);
    lv_label_set_text(lbl_volup, LV_SYMBOL_VOLUME_MAX);
    lv_label_set_text(lbl_vol, "0%");
    lv_obj_center(lbl_voldown);
    lv_obj_center(lbl_volup);
    lv_obj_t *vol_btns[] = { btn_voldown, btn_volup };
    const int vol_offsets_x[] = { -OFFSET_VOL_X, OFFSET_VOL_X };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_size(vol_btns[i], VOL_BTN_SIZE, VOL_BTN_SIZE);
        lv_obj_align(vol_btns[i], LV_ALIGN_TOP_MID, vol_offsets_x[i], OFFSET_VOL_Y);
        lv_obj_set_style_bg_color(vol_btns[i], lv_color_hex(COLOR_WILLOW_ACCENT), LV_PART_MAIN);
        lv_obj_set_style_text_color(vol_btns[i], lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(vol_btns[i], 0, LV_PART_MAIN);
    }
    lv_obj_align(lbl_vol, LV_ALIGN_TOP_MID, 0, OFFSET_VOL_Y + 13);
    lv_obj_add_event_cb(btn_voldown, cb_btn_voldown, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_voldown, cb_widget_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(btn_volup, cb_btn_volup, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_volup, cb_widget_released, LV_EVENT_RELEASED, NULL);

    // Cyrillic-capable font from ui.c (if loaded) for text labels
    if (font_willow != NULL) {
        static lv_style_t lv_st_player;
        lv_style_init(&lv_st_player);
        lv_style_set_text_font(&lv_st_player, font_willow);
        lv_obj_add_style(lbl_count, &lv_st_player, 0);
        lv_obj_add_style(lbl_track, &lv_st_player, 0);
        lv_obj_add_style(lbl_time, &lv_st_player, 0);
    }

    hdl_timer_player = lv_timer_create(cb_timer_player, 500, NULL);

    // the music icon on the main screen opens the player
    lv_obj_add_event_cb(btn_player, cb_btn_player_open, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_player, cb_widget_released, LV_EVENT_RELEASED, NULL);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "player UI initialized");
}
