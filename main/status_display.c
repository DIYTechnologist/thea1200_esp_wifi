#include "sdkconfig.h"
#include "status_display.h"

#if !CONFIG_THEA_DISPLAY_M5STACK_STOPWATCH

esp_err_t status_display_start(void) { return ESP_OK; }

#else

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "bsp/m5stack_stopwatch.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "ppp_server.h"
#include "wifi_manager.h"

static const char *TAG = "display";

/* One small internal-RAM draw buffer: the screen changes once a second, and
 * Wi-Fi and lwIP need the memory more. */
#define DRAW_LINES       24
#define REFRESH_MS       1000
#define BUTTON_POLL_MS   100
#define BRIGHTNESS_FULL  60   /* percent */
#define BRIGHTNESS_DIM   8

/* M5PM1 power chip: 0x0A is its watchdog countdown in seconds, 0 = off. */
#define PM1_ADDR         0x6E
#define PM1_REG_WDT_CNT  0x0A

/* M5IOE1 I/O expander: it switches the screen's power and reset. */
#define IOE1_ADDR        0x4F
#define IOE1_REG_REV     0x02
#define IOE1_TIMEOUT_MS  2000

#define COL_OK     lv_color_hex(0x3DDC84)
#define COL_WAIT   lv_color_hex(0xFFB020)
#define COL_ERR    lv_color_hex(0xFF5A4F)
#define COL_TEXT   lv_color_hex(0xF2F2F2)
#define COL_MUTED  lv_color_hex(0x9AA0A6)

static lv_obj_t *s_root;
static lv_obj_t *s_wifi_state, *s_wifi_ssid, *s_wifi_ip;
static lv_obj_t *s_ppp_state, *s_ppp_ip;
static lv_obj_t *s_rate, *s_uptime;

static int64_t s_last_activity_us;
static bool    s_dimmed;

/* M5Stack's own firmware turns this watchdog off at boot. The board support
 * package doesn't, and nothing here feeds it, so do the same. */
static esp_err_t disable_pmic_watchdog(void)
{
    i2c_master_dev_handle_t pm1;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = PM1_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "I2C init failed");
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &pm1),
                        TAG, "M5PM1 add failed");

    const uint8_t off[] = { PM1_REG_WDT_CNT, 0 };
    esp_err_t err = ESP_FAIL;
    /* The first transfer may only wake the chip from its I2C sleep. */
    for (int i = 0; i < 3 && err != ESP_OK; i++) {
        err = i2c_master_transmit(pm1, off, sizeof(off), 100);
        if (err != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    i2c_master_bus_rm_device(pm1);
    return err;
}

/* After a real power-on (not a reset) the expander needs a while before it
 * answers on I2C. The board support package asks once and gives up, which
 * leaves the screen black, so wait for it here. */
static esp_err_t wait_for_io_expander(void)
{
    i2c_master_dev_handle_t ioe1;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = IOE1_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "I2C init failed");
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &ioe1),
                        TAG, "M5IOE1 add failed");

    const uint8_t reg = IOE1_REG_REV;
    const int64_t start = esp_timer_get_time();
    esp_err_t err;
    int waited_ms;
    do {
        uint8_t rev;
        err = i2c_master_transmit_receive(ioe1, &reg, 1, &rev, 1, 100);
        waited_ms = (int)((esp_timer_get_time() - start) / 1000);
        if (err != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    } while (err != ESP_OK && waited_ms < IOE1_TIMEOUT_MS);
    i2c_master_bus_rm_device(ioe1);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "I/O expander ready after %d ms", waited_ms);
    }
    return err;
}

/* The CO5300 only accepts windows that start on an even column and end on an
 * odd one. */
static void round_area(lv_area_t *area)
{
    area->x1 &= ~1;
    area->x2 |= 1;
}

static void set_brightness(bool dim)
{
    if (bsp_display_brightness_set(dim ? BRIGHTNESS_DIM : BRIGHTNESS_FULL) == ESP_OK) {
        s_dimmed = dim;
    }
}

static void note_activity(void)
{
    s_last_activity_us = esp_timer_get_time();
    if (s_dimmed) {
        set_brightness(false);
    }
}

static void set_state(lv_obj_t *label, const char *text, lv_color_t color)
{
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, color, 0);
}

static void format_rate(char *buf, size_t size, uint32_t bytes_per_s)
{
    if (bytes_per_s < 1024) {
        snprintf(buf, size, "%" PRIu32 " B/s", bytes_per_s);
    } else {
        snprintf(buf, size, "%" PRIu32 ".%" PRIu32 " KB/s", bytes_per_s / 1024,
                 (bytes_per_s % 1024) * 10 / 1024);
    }
}

static void update_wifi(const wifi_status_t *w)
{
    if (!w->provisioned) {
        set_state(s_wifi_state, LV_SYMBOL_WIFI "  Not set up", COL_ERR);
        lv_label_set_text(s_wifi_ssid, "Run: make provision");
        lv_label_set_text(s_wifi_ip, "");
        return;
    }
    lv_label_set_text(s_wifi_ssid, w->ssid);
    if (!w->connected) {
        set_state(s_wifi_state, LV_SYMBOL_WIFI "  Connecting", COL_WAIT);
        lv_label_set_text(s_wifi_ip, "");
        return;
    }
    set_state(s_wifi_state, LV_SYMBOL_WIFI "  Connected", COL_OK);
    if (w->rssi) {
        lv_label_set_text_fmt(s_wifi_ip, IPSTR "   %d dBm", IP2STR(&w->ip), w->rssi);
    } else {
        lv_label_set_text_fmt(s_wifi_ip, IPSTR, IP2STR(&w->ip));
    }
}

static void update_ppp(bool up, bool usb_host)
{
    if (up) {
        set_state(s_ppp_state, LV_SYMBOL_USB "  Amiga online", COL_OK);
        lv_label_set_text(s_ppp_ip, CONFIG_THEA_PPP_PEER_IP);
    } else if (usb_host) {
        set_state(s_ppp_state, LV_SYMBOL_USB "  Waiting for PPP", COL_WAIT);
        lv_label_set_text(s_ppp_ip, "Go online on the Amiga");
    } else {
        set_state(s_ppp_state, LV_SYMBOL_USB "  No USB host", COL_ERR);
        lv_label_set_text(s_ppp_ip, "Check the cable to the THEA1200");
    }
}

static void update_traffic(void)
{
    static uint32_t last_rx, last_tx;
    static int64_t last_us;
    uint32_t rx, tx;
    char down[24], up[24];

    ppp_server_get_traffic(&rx, &tx);
    int64_t now = esp_timer_get_time();
    int64_t ms = (now - last_us) / 1000;
    if (last_us && ms > 0) {
        /* Named from the Amiga's side: what we send it is its download. */
        format_rate(down, sizeof(down), (uint32_t)((uint64_t)(tx - last_tx) * 1000 / ms));
        format_rate(up, sizeof(up), (uint32_t)((uint64_t)(rx - last_rx) * 1000 / ms));
        lv_label_set_text_fmt(s_rate, LV_SYMBOL_DOWN " %s   " LV_SYMBOL_UP " %s", down, up);
    }
    last_rx = rx;
    last_tx = tx;
    last_us = now;

    uint32_t s = (uint32_t)(now / 1000000);
    lv_label_set_text_fmt(s_uptime, "up %" PRIu32 ":%02" PRIu32 ":%02" PRIu32,
                          s / 3600, s / 60 % 60, s % 60);
}

/* Burn-in: nudge the whole layout around a small square, one step a minute. */
static void shift_pixels(void)
{
    static const int8_t steps[][2] = { {0, 0}, {4, 0}, {4, 4}, {0, 4},
                                       {-4, 4}, {-4, 0}, {-4, -4}, {0, -4} };
    static int last = -1;
    int step = (int)(esp_timer_get_time() / 60000000 % (int64_t)(sizeof(steps) / sizeof(steps[0])));
    if (step != last) {
        last = step;
        lv_obj_align(s_root, LV_ALIGN_CENTER, steps[step][0], steps[step][1]);
    }
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    static int last_state = -1;
    wifi_status_t wifi;

    wifi_manager_get_status(&wifi);
    bool ppp_up = ppp_server_is_up();
#if CONFIG_THEA_TRANSPORT_USB_SERIAL_JTAG
    bool usb_host = usb_serial_jtag_is_connected();
#else
    bool usb_host = true;   /* a bridge chip hides the host from us */
#endif

    int state = wifi.connected | ppp_up << 1 | usb_host << 2;
    if (state != last_state) {
        last_state = state;
        note_activity();
    }

    update_wifi(&wifi);
    update_ppp(ppp_up, usb_host);
    update_traffic();
    shift_pixels();

    if (CONFIG_THEA_DISPLAY_DIM_SECONDS > 0 && !s_dimmed &&
        esp_timer_get_time() - s_last_activity_us > CONFIG_THEA_DISPLAY_DIM_SECONDS * 1000000LL) {
        set_brightness(true);
    }
}

static void poll_buttons(lv_timer_t *timer)
{
    (void)timer;
    if (!gpio_get_level(BSP_BUTTON_KEYA_YELLOW_IO) || !gpio_get_level(BSP_BUTTON_KEYB_BLUE_IO)) {
        note_activity();
    }
}

static lv_obj_t *add_label(int y, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = lv_label_create(s_root);
    lv_obj_set_width(label, 350);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(label, lv_font_get_line_height(font));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    lv_label_set_text(label, "");
    return label;
}

static void build_ui(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);  /* pixel shift overhangs */

    s_root = lv_obj_create(screen);
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, BSP_LCD_H_RES, BSP_LCD_V_RES);
    lv_obj_center(s_root);

    lv_obj_t *title = add_label(58, &lv_font_montserrat_20, COL_MUTED);
    lv_label_set_text(title, "THEA1200 Wi-Fi");

    s_wifi_state = add_label(106, &lv_font_montserrat_28, COL_MUTED);
    s_wifi_ssid  = add_label(146, &lv_font_montserrat_20, COL_TEXT);
    s_wifi_ip    = add_label(174, &lv_font_montserrat_20, COL_MUTED);

    lv_obj_t *line = lv_obj_create(s_root);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, 260, 2);
    lv_obj_set_style_bg_color(line, lv_color_hex(0x3A3F44), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_align(line, LV_ALIGN_TOP_MID, 0, 218);

    s_ppp_state = add_label(240, &lv_font_montserrat_28, COL_MUTED);
    s_ppp_ip    = add_label(280, &lv_font_montserrat_20, COL_TEXT);
    s_rate      = add_label(326, &lv_font_montserrat_20, COL_TEXT);
    s_uptime    = add_label(374, &lv_font_montserrat_20, COL_MUTED);
}

esp_err_t status_display_start(void)
{
    esp_err_t err = disable_pmic_watchdog();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "M5PM1 watchdog not disabled: %s", esp_err_to_name(err));
    }

    ESP_RETURN_ON_ERROR(wait_for_io_expander(), TAG, "I/O expander not responding");

    const uint32_t buffer_pixels = BSP_LCD_H_RES * DRAW_LINES;
    const bsp_display_config_t panel_cfg = {
        .max_transfer_sz = buffer_pixels * sizeof(uint16_t),
    };
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_io_handle_t io = NULL;
    ESP_RETURN_ON_ERROR(bsp_display_new(&panel_cfg, &panel, &io), TAG, "panel init failed");

    const lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "LVGL init failed");

    /* Not bsp_display_start(): that also needs a touch controller, which
     * differs between StopWatch revisions and isn't used here. */
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = buffer_pixels,
        .hres = BSP_LCD_H_RES,
        .vres = BSP_LCD_V_RES,
        .rounder_cb = round_area,
        .flags = {
            .buff_dma = true,
            .swap_bytes = BSP_LCD_BIGENDIAN,
        },
    };
    ESP_RETURN_ON_FALSE(lvgl_port_add_disp(&disp_cfg), ESP_FAIL, TAG, "LVGL display failed");

    const gpio_config_t buttons = {
        .pin_bit_mask = 1ULL << BSP_BUTTON_KEYA_YELLOW_IO | 1ULL << BSP_BUTTON_KEYB_BLUE_IO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&buttons), TAG, "button GPIO failed");

    ESP_RETURN_ON_FALSE(lvgl_port_lock(1000), ESP_ERR_TIMEOUT, TAG, "LVGL lock timeout");
    build_ui();
    note_activity();
    set_brightness(false);
    refresh(NULL);
    lv_timer_create(refresh, REFRESH_MS, NULL);
    lv_timer_create(poll_buttons, BUTTON_POLL_MS, NULL);
    lvgl_port_unlock();

    ESP_LOGI(TAG, "Status screen up");
    return ESP_OK;
}

#endif /* CONFIG_THEA_DISPLAY_M5STACK_STOPWATCH */
