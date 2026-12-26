#include "dirent.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "i18n.h"
#include "lvgl.h"
#include "slvgl.h"
#include "system.h"
#include "timer.h"
#include "config.h"
#include "display.h"
#include "ui_info.h"
#include "ui_player.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "WILLOW/UI_INFO";

static lv_obj_t *scr_main = NULL;
static lv_obj_t *scr_info = NULL;
static lv_obj_t *lbl_info = NULL;

// pressing a widget pauses the display timer (see ui_player.c), on release
// the screen timeout countdown restarts
static void cb_widget_released(lv_event_t *ev)
{
    reset_timer(hdl_display_timer, config_get_int("display_timeout", DEFAULT_DISPLAY_TIMEOUT), false);
}

static void cb_btn_back(lv_event_t *ev)
{
    if (ui_press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_back pressed");
    ui_info_back();
}

static void cb_btn_open(lv_event_t *ev)
{
    if (ui_press_wakes_screen()) {
        return;
    }
    ESP_LOGD(TAG, "btn_info pressed");
    ui_info_open();
}

static void get_ssid(char *buf, size_t len)
{
    wifi_config_t cfg_wifi = { 0 };
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg_wifi) == ESP_OK && cfg_wifi.sta.ssid[0] != 0) {
        snprintf(buf, len, "%.*s", (int) sizeof(cfg_wifi.sta.ssid), (char *) cfg_wifi.sta.ssid);
    } else {
        snprintf(buf, len, "(not set)");
    }
}

static void get_ip(char *buf, size_t len)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip_info = { 0 };
    if (netif != NULL && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
        snprintf(buf, len, IPSTR, IP2STR(&ip_info.ip));
    } else {
        snprintf(buf, len, "(no IP)");
    }
}

static void get_sd(char *buf, size_t len)
{
    if (!sd_card_inited) {
        snprintf(buf, len, "%s", localize_text("SD: not mounted"));
        return;
    }

    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info("/sdcard", &total_bytes, &free_bytes) == ESP_OK) {
        snprintf(buf, len, "%s: %" PRIu64 " MB (%s %" PRIu64 " MB)",
                 localize_text("SD: mounted"), total_bytes / (1024 * 1024),
                 localize_text("free"), free_bytes / (1024 * 1024));
    } else {
        snprintf(buf, len, "%s, %s", localize_text("SD: mounted"), localize_text("size unknown"));
    }
}

static void build_info_text(char *buf, size_t len)
{
    char ssid[40];
    char ip[20];
    char sd[96];
    uint8_t mac[6] = { 0 };

    get_ssid(ssid, sizeof(ssid));
    get_ip(ip, sizeof(ip));
    get_sd(sd, sizeof(sd));
    esp_wifi_get_mac(WIFI_IF_STA, mac);

    snprintf(buf, len,
             "WiFi: %s\nIP: %s\nMAC: %02x:%02x:%02x:%02x:%02x:%02x\n%s",
             ssid, ip, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], sd);
}

void ui_info_open(void)
{
    if (scr_info == NULL || scr_main == NULL) {
        return;
    }

    char text[256];
    build_info_text(text, sizeof(text));

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        lv_label_set_text(lbl_info, text);
        if (lv_scr_act() != scr_info) {
            lv_scr_load_anim(scr_info, LV_SCR_LOAD_ANIM_FADE_IN, 300, 0, false);
        }
        lvgl_port_unlock();
    }
}

void ui_info_back(void)
{
    if (scr_main == NULL || scr_info == NULL) {
        return;
    }

    if (lvgl_port_lock(lvgl_lock_timeout)) {
        if (lv_scr_act() != scr_main) {
            lv_scr_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_OUT, 300, 0, false);
        }
        lvgl_port_unlock();
    }
}

void ui_info_init(void)
{
    if (ld == NULL) {
        ESP_LOGW(TAG, "display not initialized, skipping info UI");
        return;
    }

    scr_main = lv_scr_act();

    if (!lvgl_port_lock(lvgl_lock_timeout)) {
        return;
    }

    scr_info = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_info, lv_color_hex(0x583759), LV_PART_MAIN);
    lv_obj_set_style_text_color(scr_info, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_info, cb_scr, LV_EVENT_ALL, NULL);

    // back button, top row left of the title
    lv_obj_t *btn_back = lv_btn_create(scr_info);
    lv_obj_set_size(btn_back, 40, 40);
    lv_obj_align(btn_back, LV_ALIGN_TOP_MID, -55, 27);
    lv_obj_set_style_bg_opa(btn_back, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_back, 0, LV_PART_MAIN);
    lv_obj_t *lbl_back = lv_label_create(btn_back);
    lv_label_set_text(lbl_back, LV_SYMBOL_LEFT);
    lv_obj_center(lbl_back);
    lv_obj_add_event_cb(btn_back, cb_btn_back, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_back, cb_widget_released, LV_EVENT_RELEASED, NULL);

    lbl_info = lv_label_create(scr_info);
    lv_label_set_text(lbl_info, "");
    lv_label_set_long_mode(lbl_info, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_info, 340);
    lv_obj_set_style_text_align(lbl_info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl_info, LV_ALIGN_TOP_MID, 0, 110);
    if (font_willow != NULL) {
        static lv_style_t lv_st_info;
        lv_style_init(&lv_st_info);
        lv_style_set_text_font(&lv_st_info, font_willow);
        lv_obj_add_style(lbl_info, &lv_st_info, 0);
    }

    // entry button on the main screen, about where the player volume % is shown
    lv_obj_t *btn_net = lv_btn_create(scr_main);
    lv_obj_set_size(btn_net, 48, 48);
    lv_obj_align(btn_net, LV_ALIGN_TOP_MID, 0, 300);
    lv_obj_set_style_bg_opa(btn_net, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_net, 0, LV_PART_MAIN);
    lv_obj_set_style_border_opa(btn_net, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_opa(btn_net, 0, LV_STATE_FOCUSED);
    lv_obj_t *lbl_net = lv_label_create(btn_net);
    lv_label_set_text(lbl_net, LV_SYMBOL_SETTINGS);
    lv_obj_center(lbl_net);
    lv_obj_add_event_cb(btn_net, cb_btn_open, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(btn_net, cb_widget_released, LV_EVENT_RELEASED, NULL);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "info UI initialized");
}
