// SPDX-License-Identifier: AGPL-3.0-only
#include "panel8266.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/rtc.h"
#include "esp8266/gpio_register.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "panel_playout.h"
#include "pu8266_log.h"
#include "sh1106.h"
#include "soft_i2c.h"

#define STREAM_REPORT_MS UINT32_C(10000)

static SemaphoreHandle_t lock;
static QueueHandle_t actions;
static TaskHandle_t worker, publisher;
static panel8266_settings_t requested;
static unsigned config_revision;
static panel_frame_t picture;
static bool picture_pending;
static panel_input_stats_t input_stats;
static volatile unsigned busy_frames;
static uint64_t last_frame_at;
static bool online;

static uint32_t clk_mask, dt_mask;
static volatile panel_encoder_rotation_t rotation;

/* The RTOS SDK provides this ROM-compatible hook in system_api.c. */
extern void ets_update_cpu_frequency(uint32_t ticks_per_us);

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void IRAM_ATTR encoder_edge(void *unused)
{
    (void)unused;
    uint32_t inputs = GPIO_REG_READ(GPIO_IN_ADDRESS);
    panel_encoder_rotation_edge(&rotation, inputs & clk_mask, inputs & dt_mask);
}

static bool encoder_open(const panel_pins_t *pins, uint8_t steps_per_detent)
{
    gpio_config_t inputs = {
        .pin_bit_mask = (1u << pins->clk) | (1u << pins->dt) | (1u << pins->button),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&inputs) != ESP_OK) return false;
    int err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    clk_mask = 1u << pins->clk;
    dt_mask = 1u << pins->dt;
    rotation = (panel_encoder_rotation_t){
        .phase = (gpio_get_level(pins->clk) << 1) | gpio_get_level(pins->dt),
        .steps_per_detent = steps_per_detent,
    };
    if (gpio_isr_handler_add(pins->clk, encoder_edge, NULL) != ESP_OK) return false;
    if (gpio_isr_handler_add(pins->dt, encoder_edge, NULL) != ESP_OK ||
        gpio_set_intr_type(pins->clk, GPIO_INTR_ANYEDGE) != ESP_OK ||
        gpio_set_intr_type(pins->dt, GPIO_INTR_ANYEDGE) != ESP_OK) {
        gpio_isr_handler_remove(pins->clk);
        gpio_isr_handler_remove(pins->dt);
        return false;
    }
    return true;
}

static void emit_action(void *unused, const char *action)
{
    (void)unused;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool queued = online && xQueueSend(actions, &action, 0) == pdTRUE;
    xSemaphoreGive(lock);
    if (queued) xTaskNotifyGive(publisher);
}

static void scan_encoder(const panel8266_settings_t *config, panel_encoder_t *encoder, uint32_t time)
{
    portENTER_CRITICAL();
    const panel_encoder_turns_t turns = rotation.turns;
    rotation.turns = (panel_encoder_turns_t){0};
    portEXIT_CRITICAL();
    panel_encoder_poll(encoder, &config->encoder, turns,
                       !gpio_get_level(config->pins.button), time, emit_action, NULL);
}

typedef struct {
    soft_i2c_t bus;
    const panel8266_settings_t *config;
    panel_encoder_t *encoder;
    bool encoder_ready;
} panel_display_t;

static bool display_write(void *context, const uint8_t *bytes, size_t length)
{
    panel_display_t *display = context;
    if (display->encoder_ready) {
        scan_encoder(display->config, display->encoder, now_ms());
    }
    return soft_i2c_write(&display->bus, bytes, length);
}

static void wake_display(void *context)
{
    xTaskNotifyGive((TaskHandle_t)context);
}

static void report_stream(panel_output_stats_t *output)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const panel_input_stats_t input = input_stats;
    input_stats = (panel_input_stats_t){0};
    xSemaphoreGive(lock);
    portENTER_CRITICAL();
    const unsigned busy = busy_frames;
    busy_frames = 0;
    portEXIT_CRITICAL();
    if (input.accepted || input.rejected || busy || output->painted || output->failed) {
        pu8266_log(PU8266_LOG_DEBUG, "display",
                   "Stream accepted=%u rejected=%u busy=%u skipped=%u replaced=%u gap=%ums",
                   input.accepted, input.rejected, busy, input.skipped, input.replaced, input.max_gap_ms);
        pu8266_log(PU8266_LOG_DEBUG, "display", "Painted=%u unchanged=%u failed=%u max=%uus",
                   output->painted, output->unchanged, output->failed, output->max_draw_us);
    }
    *output = (panel_output_stats_t){0};
}

static void panel_task(void *unused)
{
    (void)unused;
    uint8_t pixels[PANEL_FRAME_MAX_BYTES];
    panel8266_settings_t config = {0};
    panel_encoder_t encoder;
    panel_display_t transport = {.config = &config, .encoder = &encoder};
    sh1106_t display = {.write = display_write, .context = &transport};
    sh1106_span_t spans[SH1106_MAX_PAGES];
    panel_playout_t playout = {0};
    panel_output_stats_t output = {0};
    esp_timer_handle_t wake = NULL;
    const esp_timer_create_args_t timer = {
        .callback = wake_display, .arg = xTaskGetCurrentTaskHandle(), .name = "panel_wake",
    };
    if (esp_timer_create(&timer, &wake) != ESP_OK) wake = NULL;
    unsigned configured = 0;
    uint32_t retry_at = 0;
    uint32_t next_report = now_ms() + STREAM_REPORT_MS;
    bool bus_ready = false, display_ready = false, repaint = true;
    for (;;) {
        uint32_t time = now_ms();
        panel8266_settings_t next;
        xSemaphoreTake(lock, portMAX_DELAY);
        unsigned revision = config_revision;
        if (revision != configured) next = requested;
        const bool pending = revision == configured && picture_pending;
        uint32_t wait_us = 0;
        bool draw = false;
        if (pending && display_ready) {
            const uint64_t now = (uint64_t)esp_timer_get_time();
            wait_us = panel_playout_wait(&playout, &picture, last_frame_at, now);
            if (!wait_us) {
                sh1106_stage(&display, pixels, picture.pixels, repaint, spans);
                panel_playout_start(&playout, &picture, now);
                repaint = false;
                picture_pending = false;
                draw = true;
            }
        }
        xSemaphoreGive(lock);

        if (revision != configured) {
            if (transport.encoder_ready) {
                gpio_isr_handler_remove(config.pins.clk);
                gpio_isr_handler_remove(config.pins.dt);
            }
            config = next;
            configured = revision;
            playout = (panel_playout_t){0};
            portENTER_CRITICAL();
            rtc_clk_cpu_freq_set(config.cpu_hz == 160000000 ? RTC_CPU_FREQ_160M : RTC_CPU_FREQ_80M);
            ets_update_cpu_frequency(config.cpu_hz / 1000000u);
            portEXIT_CRITICAL();
            bus_ready = soft_i2c_configure(&transport.bus, config.pins.scl, config.pins.sda,
                                          config.cpu_hz, config.i2c_hz, config.address);
            display.width = config.width;
            display.height = config.height;
            display_ready = false;
            retry_at = time;
            transport.encoder_ready = config.encoder_enabled &&
                encoder_open(&config.pins, (uint8_t)config.encoder.steps_per_detent);
            if (transport.encoder_ready) {
                panel_encoder_init(&encoder, !gpio_get_level(config.pins.button), time);
            } else if (config.encoder_enabled) {
                pu8266_log(PU8266_LOG_ERROR, "encoder", "GPIO initialization failed");
            }
        }

        if (transport.encoder_ready) scan_encoder(&config, &encoder, time);
        if (!display_ready && bus_ready && (int32_t)(time - retry_at) >= 0) {
            display_ready = sh1106_init(&display);
            repaint = true;
            if (display_ready) pu8266_log(PU8266_LOG_INFO, "display", "SH1106 ready");
            else pu8266_log(PU8266_LOG_DEBUG, "display", "No response at I2C address 0x%02x", config.address);
            retry_at = time + 1000;
        } else if (draw) {
            const bool changed = panel_display_changed(spans, display.height);
            const uint64_t started = (uint64_t)esp_timer_get_time();
            if (!changed) {
                ++output.unchanged;
            } else if (sh1106_render(&display, pixels, spans)) {
                ++output.painted;
            } else {
                ++output.failed;
                display_ready = false;
                retry_at = time + 1000;
                xSemaphoreTake(lock, portMAX_DELAY);
                picture_pending = picture.initialized;
                xSemaphoreGive(lock);
                pu8266_log(PU8266_LOG_WARNING, "display", "I2C transfer failed; retrying display setup");
            }
            const uint64_t finished = (uint64_t)esp_timer_get_time();
            const unsigned elapsed = (unsigned)(finished - started);
            if (elapsed > output.max_draw_us) output.max_draw_us = elapsed;
            /* Leave time for MQTT even if bit-banged I2C took the whole slot. */
            if (finished >= playout.next_at) vTaskDelay(1);
        }
        if ((int32_t)(time - next_report) >= 0) {
            report_stream(&output);
            next_report = time + STREAM_REPORT_MS;
        }
        bool armed = false;
        if (wait_us && wake) {
            const uint64_t now = (uint64_t)esp_timer_get_time();
            if (playout.next_at <= now) continue;
            const uint64_t delay = playout.next_at - now;
            if (delay < 10000) armed = esp_timer_start_once(wake, delay) == ESP_OK;
        }
        (void)ulTaskNotifyTake(pdTRUE, 1);
        if (armed) (void)esp_timer_stop(wake);
    }
}

esp_err_t panel8266_start(const panel8266_settings_t *initial, TaskHandle_t output_task)
{
    lock = xSemaphoreCreateMutex();
    actions = xQueueCreate(PANEL_ENCODER_ACTION_QUEUE, sizeof(const char *));
    if (lock && actions) {
        requested = *initial;
        config_revision = 1;
        publisher = output_task;
        if (xTaskCreate(panel_task, "panel", 3072, NULL, 5, &worker) == pdPASS) return ESP_OK;
    }
    if (actions) vQueueDelete(actions);
    if (lock) vSemaphoreDelete(lock);
    return ESP_ERR_NO_MEM;
}

void panel8266_configure(const panel8266_settings_t *next)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (memcmp(&requested, next, sizeof(requested)) != 0) {
        requested = *next;
        ++config_revision;
        panel_frame_invalidate(&picture);
        picture_pending = false;
        xTaskNotifyGive(worker);
    }
    xSemaphoreGive(lock);
}

void panel8266_connect(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    online = true;
    xSemaphoreGive(lock);
}

void panel8266_disconnect(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    online = false;
    panel_frame_invalidate(&picture);
    picture_pending = false;
    xQueueReset(actions);
    xSemaphoreGive(lock);
}

void panel8266_receive(const uint8_t *packet, size_t length)
{
    if (xSemaphoreTake(lock, 0) != pdTRUE) {
        portENTER_CRITICAL();
        ++busy_frames;
        portEXIT_CRITICAL();
        return;
    }
    const uint32_t prior_stream = picture.initialized ? picture.stream : 0;
    const uint32_t prior_sequence = picture.sequence;
    const bool accepted = panel_frame_receive(&picture, requested.width, requested.height, packet, length);
    if (accepted) {
        const uint64_t now = (uint64_t)esp_timer_get_time();
        panel_input_accepted(&input_stats, &picture, prior_stream, prior_sequence,
                             picture_pending, (uint32_t)((now - last_frame_at) / 1000u));
        last_frame_at = now;
        picture_pending = true;
    } else {
        ++input_stats.rejected;
    }
    xSemaphoreGive(lock);
    if (accepted) xTaskNotifyGive(worker);
}

const char *panel8266_next_action(void)
{
    const char *action = NULL;
    (void)xQueueReceive(actions, &action, 0);
    return action;
}
