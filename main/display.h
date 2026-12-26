#include "periph_lcd.h"

typedef struct {
    int period_ms;
} willow_strobe_parms_t;

extern esp_lcd_panel_handle_t hdl_lcd;

esp_err_t init_display(void);
void display_backlight_strobe_task(void *data);
void display_set_backlight(const bool on, const bool max);
bool display_is_backlight_on(void);
void display_set_backlight_lock(const bool lock);
bool display_is_backlight_locked(void);
