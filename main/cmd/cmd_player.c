#include "cmd_player.h"
#include "player.h"
#include "argtable3/argtable3.h"
#include "board.h"
#include "esp_console.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdcard_list.h"
#include "system.h"
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "WILLOW/CMD_PLAYER";



static int play_mp3(int argc, char **argv)
{
    ESP_LOGI(TAG, "begin player_play");
    player_play();
    return 0;
}

static int pause_mp3(int argc, char **argv)
{
    ESP_LOGI(TAG, "begin player_toggle_pause");
    player_toggle_pause();
    return 0;
}

static int prev_mp3(int argc, char **argv)
{
    ESP_LOGI(TAG, "begin player_prev");
    player_prev();
    return 0;
}

static int stop_mp3(int argc, char **argv)
{
    ESP_LOGI(TAG, "begin player_stop");
    player_stop();
    return 0;
}

static int list_playlist(int argc, char **argv)
{
    if (!sd_card_inited || sdcard_list_handle == NULL) {
        ESP_LOGE(TAG, "sd card was not inited");
        return 1;
    }
    ESP_LOGI(TAG, "showing sdcard playlist (%d files):", sdcard_list_get_url_num(sdcard_list_handle));
    sdcard_list_show(sdcard_list_handle);
    return 0;
}

static int sdcard_diag(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "remount") == 0) {
        if (sd_card_inited) {
            ESP_LOGW(TAG, "sd card already inited, remount skipped");
        } else {
            ESP_LOGI(TAG, "attempting sdcard remount...");
            esp_err_t err = audio_board_sdcard_init(hdl_pset, SD_MODE_4_LINE);
            if (err == ESP_OK) {
                sd_card_inited = true;
                ESP_LOGI(TAG, "remount OK, scanning playlist");
                player_init();
            } else {
                ESP_LOGE(TAG, "remount failed: %s", esp_err_to_name(err));
            }
        }
    }

    ESP_LOGI(TAG, "=== sdcard diagnostics ===");
    ESP_LOGI(TAG, "sd_card_inited flag: %s", sd_card_inited ? "TRUE" : "FALSE");
    ESP_LOGI(TAG, "sdcard_list_handle: %s", sdcard_list_handle != NULL ? "created" : "NULL");

    DIR *dir = opendir("/sdcard");
    if (dir == NULL) {
        ESP_LOGE(TAG, "opendir('/sdcard') FAILED, errno=%d (%s)", errno, strerror(errno));
        ESP_LOGI(TAG, "verdict: not mounted. Check: card inserted, contacts, FAT32 format.");
        ESP_LOGI(TAG, "retry without reboot: psd remount");
        return 1;
    }
    ESP_LOGI(TAG, "opendir('/sdcard'): OK, filesystem mounted");

    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info("/sdcard", &total_bytes, &free_bytes) == ESP_OK) {
        ESP_LOGI(TAG, "capacity: total %" PRIu64 " MB, free %" PRIu64 " MB",
                 total_bytes / (1024 * 1024), free_bytes / (1024 * 1024));
    } else {
        ESP_LOGW(TAG, "esp_vfs_fat_info failed");
    }

    int dirs = 0;
    int files = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        char path[300];
        snprintf(path, sizeof(path), "/sdcard/%s", ent->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            dirs++;
            ESP_LOGI(TAG, "  [DIR ] %s", ent->d_name);
        } else {
            files++;
            if (files <= 20) {
                ESP_LOGI(TAG, "  [FILE] %s (%" PRIu32 " bytes)", ent->d_name, (uint32_t)st.st_size);
            }
        }
    }
    closedir(dir);
    ESP_LOGI(TAG, "root: %d dirs, %d files", dirs, files);
    if (dirs + files == 0) {
        ESP_LOGW(TAG, "root directory is EMPTY - card may be broken or unformatted");
    }
    ESP_LOGI(TAG, "verdict: mounted OK. Use 'plist' to show the scanned playlist.");
    return 0;
}



void register_player_commands(void)
{
    const esp_console_cmd_t play_cmd = {
        .command = "pplay",
        .help = "Start playing mp3/wav from sdcard. Can be used as a 'Next Track' command when executed during playback",
        .hint = NULL,
        .func = &play_mp3,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&play_cmd));
    const esp_console_cmd_t pause_cmd = {
        .command = "ppause",
        .help = "Pause or resume playing mp3 file from sdcard",
        .hint = NULL,
        .func = &pause_mp3,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&pause_cmd));
    const esp_console_cmd_t prev_cmd = {
        .command = "pprev",
        .help = "Play previous mp3 file from sdcard playlist",
        .hint = NULL,
        .func = &prev_mp3,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&prev_cmd));
    const esp_console_cmd_t stop_cmd = {
        .command = "pstop",
        .help = "Stop playing mp3 file from sdcard",
        .hint = NULL,
        .func = &stop_mp3,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&stop_cmd));
    const esp_console_cmd_t list_cmd = {
        .command = "plist",
        .help = "Show mp3/wav playlist from sdcard",
        .hint = NULL,
        .func = &list_playlist,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&list_cmd));
    const esp_console_cmd_t psd_cmd = {
        .command = "psd",
        .help = "SD card diagnostics (mount, capacity, root listing). 'psd remount' retries mounting",
        .hint = "[remount]",
        .func = &sdcard_diag,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&psd_cmd));
}
