/*
 * Elecrow CrowPanel 2.13" (DIE01021S) e-paper backend for Muse Gadget SDK.
 * SSD1680, 122x250 visible, SPI: SCK12 MOSI11 RES10 DC13 CS14 BUSY9.
 * Frame format matches epaper_status.c: 1bpp, MSB leftmost, 1 = white,
 * row_bytes = width/8. Width reported as 128 (122 visible + 6 off-panel
 * columns) because the ditherer requires a multiple of 8.
 * Init/update sequence follows the SSD1680 datasheet OTP-waveform flow
 * (same family as GxEPD2_213_BN). UNTESTED on hardware.
 */
#include "epd_panel.h"
#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "link.led";
#define EPD_HOST SPI2_HOST
#define PIN_SCK 12
#define PIN_MOSI 11
#define PIN_RES 10
#define PIN_DC 13
#define PIN_CS 14
#define PIN_BUSY 9
#define PIN_PWR 7  // panel power rail enable (3.3_CTL); must be high
#define EPD_W 128
#define EPD_H 250
#define ROW_BYTES (EPD_W / 8)
#define FRAME_BYTES (ROW_BYTES * EPD_H)
#define CHUNK (ROW_BYTES * 40)

static spi_device_handle_t s_spi;
static uint8_t *s_chunk;

static esp_err_t epd_write(bool data, const uint8_t *buf, size_t len) {
    gpio_set_level(PIN_DC, data);
    gpio_set_level(PIN_CS, 0);
    while (len) {
        size_t n = len < CHUNK ? len : CHUNK;
        memcpy(s_chunk, buf, n);
        spi_transaction_t t = {.length = n * 8, .tx_buffer = s_chunk};
        esp_err_t err = spi_device_polling_transmit(s_spi, &t);
        if (err != ESP_OK) { gpio_set_level(PIN_CS, 1); return err; }
        buf += n; len -= n;
    }
    gpio_set_level(PIN_PWR, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_CS, 1);
    return ESP_OK;
}
static esp_err_t epd_cmd(uint8_t cmd, const uint8_t *data, size_t len) {
    esp_err_t err = epd_write(false, &cmd, 1);
    if (err == ESP_OK && len) err = epd_write(true, data, len);
    return err;
}
static esp_err_t wait_idle(void) {
    int64_t give_up = esp_timer_get_time() + 10000 * 1000LL;
    while (gpio_get_level(PIN_BUSY) == 1) {
        if (esp_timer_get_time() > give_up) return ESP_ERR_TIMEOUT;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return ESP_OK;
}

static esp_err_t ssd1680_init(void) {
    const gpio_config_t out = {
        .pin_bit_mask = 1ULL << PIN_DC | 1ULL << PIN_RES | 1ULL << PIN_CS | 1ULL << PIN_PWR,
        .mode = GPIO_MODE_OUTPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    const gpio_config_t busy = {.pin_bit_mask = 1ULL << PIN_BUSY,
                                .mode = GPIO_MODE_INPUT};
    esp_err_t err = gpio_config(&out);
    if (err == ESP_OK) err = gpio_config(&busy);
    gpio_set_level(PIN_CS, 1);
    gpio_set_level(PIN_RES, 1);
    const spi_bus_config_t bus = {.sclk_io_num = PIN_SCK, .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1, .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = CHUNK};
    const spi_device_interface_config_t dev = {.mode = 0,
        .clock_speed_hz = 10 * 1000 * 1000, .spics_io_num = -1, .queue_size = 1};
    s_chunk = heap_caps_malloc(CHUNK, MALLOC_CAP_DMA);
    if (!s_chunk) return ESP_ERR_NO_MEM;
    if (err == ESP_OK) err = spi_bus_initialize(EPD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err == ESP_OK) err = spi_bus_add_device(EPD_HOST, &dev, &s_spi);
    return err;
}

static esp_err_t ssd1680_update(const uint8_t *frame, const uint8_t *prev, bool full) {
    /* Partial (differential) refresh when the caller allows it and we have
       the previous frame: ~0.4-1s instead of ~2.3s full, no flashing.
       Caller forces a full refresh every 10th update to clear ghosting. */
    /* The SDK image path always requests full; apply our own policy:
       partial for 9 updates, then a full refresh to clear ghosting. */
    static int s_since_full = 100;
    bool partial = prev != NULL && s_since_full < 9;
    (void)full;
    gpio_set_level(PIN_RES, 0); vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RES, 1); vTaskDelay(pdMS_TO_TICKS(10));
    esp_err_t err = wait_idle();
    if (err == ESP_OK) err = epd_cmd(0x12, NULL, 0);          // SW reset
    if (err == ESP_OK) err = wait_idle();
    const uint8_t drv[] = {0xF9, 0x00, 0x00};                  // 250 gates
    if (err == ESP_OK) err = epd_cmd(0x01, drv, sizeof(drv));
    const uint8_t entry = 0x01;                                // X inc, Y dec
    if (err == ESP_OK) err = epd_cmd(0x11, &entry, 1);
    const uint8_t xr[] = {0x00, 0x0F};                         // RAM X 0..15
    if (err == ESP_OK) err = epd_cmd(0x44, xr, sizeof(xr));
    const uint8_t yr[] = {0xF9, 0x00, 0x00, 0x00};             // RAM Y 249..0
    if (err == ESP_OK) err = epd_cmd(0x45, yr, sizeof(yr));
    const uint8_t border = 0x05;
    if (err == ESP_OK) err = epd_cmd(0x3C, &border, 1);
    const uint8_t temp = 0x80;                                 // internal sensor
    if (err == ESP_OK) err = epd_cmd(0x18, &temp, 1);
    const uint8_t cx = 0x00;
    if (err == ESP_OK) err = epd_cmd(0x4E, &cx, 1);
    const uint8_t cy[] = {0xF9, 0x00};
    if (err == ESP_OK) err = epd_cmd(0x4F, cy, sizeof(cy));
    if (err == ESP_OK) err = wait_idle();
    if (partial) {
        /* Previous frame into red/old RAM (0x26), then reset counters. */
        if (err == ESP_OK) err = epd_cmd(0x26, prev, FRAME_BYTES);
        if (err == ESP_OK) err = epd_cmd(0x4E, &cx, 1);
        if (err == ESP_OK) err = epd_cmd(0x4F, cy, sizeof(cy));
        if (err == ESP_OK) err = wait_idle();
    }
    if (err == ESP_OK) err = epd_cmd(0x24, frame, FRAME_BYTES);
    const uint8_t seq = partial ? 0xFC : 0xF7;
    if (err == ESP_OK) err = epd_cmd(0x22, &seq, 1);
    int64_t start = esp_timer_get_time();
    if (err == ESP_OK) err = epd_cmd(0x20, NULL, 0);
    if (err == ESP_OK) err = wait_idle();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "e-paper refresh failed: %s", esp_err_to_name(err));
        return err;
    }
    s_since_full = partial ? s_since_full + 1 : 0;
    ESP_LOGI(TAG, "e-paper %s refresh in %d ms", partial ? "partial" : "full",
             (int)((esp_timer_get_time() - start) / 1000));
    return ESP_OK;
}

static const epd_panel_t s_panel = {
    .name = "Elecrow CrowPanel 2.13 SSD1680",
    .depth = "1 bit per pixel",
    .width = EPD_W, .height = EPD_H, .bits_per_pixel = 1,
    .title_y = 4, .title_max_scale = 1, .anim_scale = 2, .anim_y = 44,
    .status_y = 220, .status_scale = 1,
    .init = ssd1680_init, .update = ssd1680_update,
};
const epd_panel_t *epd_panel_get(void) { return &s_panel; }
