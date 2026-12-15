// SPDX-License-Identifier: AGPL-3.0-only
#include <ctype.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_ota_ops.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "panel_encoder.h"
#include "panel_frame.h"
#include "panel_pins.h"
#include "panel_playout.h"
#include "provision.h"
#include "pu_client.h"
#include "sh1106.h"

#define PANEL_COMPONENT "control_panel"
#define RETRY_DISPLAY_MS UINT32_C(2500)
#define I2C_TIMEOUT_MS 150
#define STREAM_REPORT_MS UINT32_C(10000)

typedef struct {
    panel_pins_t pins;
    uint16_t width;
    uint16_t height;
    uint8_t address;
    uint32_t i2c_hz;
    int cpu_mhz;
    bool encoder_enabled;
    panel_encoder_options_t encoder;
} panel_settings_t;

typedef struct {
    pu_client_t *client;
    panel_boot_options_t boot;
    TaskHandle_t task;
    QueueHandle_t actions;
    SemaphoreHandle_t frame_lock;
    atomic_bool settings_changed;
    atomic_uint busy_frames;

    panel_frame_queue_t frames;
    panel_input_stats_t input_stats;
    uint16_t receive_width;
    uint16_t receive_height;
    bool repaint;
    uint8_t draw_pixels[PANEL_FRAME_MAX_BYTES];
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t display;

    portMUX_TYPE gpio_lock;
    bool encoder_ready;
    int encoder_clk;
    int encoder_dt;
    int encoder_button;
    panel_encoder_options_t encoder_options;
    panel_encoder_rotation_t rotation;
    panel_encoder_t encoder;
} panel_app_t;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void panel_log(pu_client_t *client, pu_log_level_t level, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void panel_log(pu_client_t *client, pu_log_level_t level, const char *format, ...)
{
    char message[144];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    if (client) {
        pu_client_log(client, level, PANEL_COMPONENT ": %s", message);
    } else {
        printf("%lld ms CRITICAL " PANEL_COMPONENT ": %s\n",
               (long long)(esp_timer_get_time() / 1000), message);
    }
}

static bool read_int(pu_client_t *client, const char *key, int64_t fallback,
                     int64_t minimum, int64_t maximum, int64_t *value)
{
    *value = fallback;
    const esp_err_t err = pu_client_env_get_int64(client, key, value);
    return (err == ESP_OK || err == ESP_ERR_NOT_FOUND) && *value >= minimum && *value <= maximum;
}

static bool read_pin(pu_client_t *client, const char *key, int fallback, bool output, int *pin)
{
    int64_t value;
    if (!read_int(client, key, -1, -1, GPIO_NUM_MAX - 1, &value)) {
        return false;
    }
    *pin = value == -1 ? fallback : (int)value;
    return output ? GPIO_IS_VALID_OUTPUT_GPIO(*pin) : GPIO_IS_VALID_GPIO(*pin);
}

static bool read_settings(pu_client_t *client, panel_settings_t *settings)
{
#if CONFIG_IDF_TARGET_ESP32
    const panel_pins_t pins = PANEL_PINS_ESP32;
#elif CONFIG_IDF_TARGET_ESP32S2 || CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32S31
    const panel_pins_t pins = PANEL_PINS_ESP32S;
#elif CONFIG_IDF_TARGET_ESP32C3
    const panel_pins_t pins = PANEL_PINS_ESP32C3;
#else
    const panel_pins_t pins = PANEL_PINS_ESP32C;
#endif
    int64_t cpu_hz, i2c_hz, width, height, debounce, double_click, long_press, steps;
    char address[5] = "0x3c";
    esp_err_t err = pu_client_env_get_string(client, "I2C_ADDRESS", address, sizeof(address));
    if ((err != ESP_OK && err != ESP_ERR_NOT_FOUND) ||
        strlen(address) != 4 || address[0] != '0' || (address[1] != 'x' && address[1] != 'X') ||
        !isxdigit((unsigned char)address[2]) || !isxdigit((unsigned char)address[3])) {
        return false;
    }
    const unsigned long i2c_address = strtoul(address, NULL, 16);
    if (i2c_address < 0x08 || i2c_address > 0x77 ||
        !read_int(client, "FREQ", -1, -1, 360000000, &cpu_hz) ||
        (cpu_hz != -1 && (cpu_hz < 1000000 || cpu_hz % 1000000 != 0)) ||
        !read_int(client, "I2C_FREQUENCY", -1, -1, 400000, &i2c_hz) ||
        (i2c_hz != -1 && i2c_hz < 10000) ||
        !read_int(client, "DISPLAY_WIDTH", 128, 1, PANEL_FRAME_MAX_WIDTH, &width) ||
        !read_int(client, "DISPLAY_HEIGHT", 64, 16, PANEL_FRAME_MAX_HEIGHT, &height) ||
        !read_int(client, "BUTTON_DEBOUNCE_TIME", 20, 1, 1000, &debounce) ||
        !read_int(client, "BUTTON_DOUBLE_CLICK_TIME", 250, 1, 10000, &double_click) ||
        !read_int(client, "BUTTON_LONG_PRESS_TIME", 400, 1, 10000, &long_press) ||
        !read_int(client, "ENCODER_STEPS_PER_DETENT", 4, 1, 16, &steps)) {
        return false;
    }
    *settings = (panel_settings_t){
        .cpu_mhz = cpu_hz == -1 ? CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ : (int)(cpu_hz / 1000000),
        .i2c_hz = i2c_hz == -1 ? 400000 : (uint32_t)i2c_hz,
        .address = (uint8_t)i2c_address,
        .width = (uint16_t)width,
        .height = (uint16_t)height,
        .encoder_enabled = true,
        .encoder = {.debounce_ms = debounce, .double_click_ms = double_click,
                    .long_press_ms = long_press, .steps_per_detent = steps},
    };
    err = pu_client_env_get_bool(client, "FF_ENCODER_ENABLE", &settings->encoder_enabled);
    if ((err != ESP_OK && err != ESP_ERR_NOT_FOUND) ||
        !read_pin(client, "PIN_SCL", pins.scl, true, &settings->pins.scl) ||
        !read_pin(client, "PIN_SDA", pins.sda, true, &settings->pins.sda)) {
        return false;
    }
    if (settings->encoder_enabled &&
        (!read_pin(client, "PIN_BUTTON", pins.button, false, &settings->pins.button) ||
         !read_pin(client, "PIN_ENCODER_DT", pins.dt, false, &settings->pins.dt) ||
         !read_pin(client, "PIN_ENCODER_CLK", pins.clk, false, &settings->pins.clk))) {
        return false;
    }
    const int assigned[] = {settings->pins.scl, settings->pins.sda, settings->pins.button,
                            settings->pins.dt, settings->pins.clk};
    const size_t count = settings->encoder_enabled ? 5u : 2u;
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (assigned[i] == assigned[j]) {
                return false;
            }
        }
    }
    return true;
}

static void scan_encoder(panel_app_t *app);

static bool display_write(void *context, const uint8_t *bytes, size_t length)
{
    panel_app_t *app = context;
    scan_encoder(app);
    return i2c_master_transmit(app->display, bytes, length, I2C_TIMEOUT_MS) == ESP_OK;
}

static sh1106_t display_driver(panel_app_t *app, const panel_settings_t *settings)
{
    return (sh1106_t){settings->width, settings->height, display_write, app};
}

static void display_stop(panel_app_t *app)
{
    if (app->display) {
        i2c_master_bus_rm_device(app->display);
        app->display = NULL;
    }
    if (app->bus) {
        i2c_del_master_bus(app->bus);
        app->bus = NULL;
    }
}

static esp_err_t display_start(panel_app_t *app, const panel_settings_t *settings)
{
    const i2c_master_bus_config_t bus = {
        .i2c_port = -1,
        .scl_io_num = settings->pins.scl,
        .sda_io_num = settings->pins.sda,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = settings->address,
        .scl_speed_hz = settings->i2c_hz,
    };
    esp_err_t err = i2c_new_master_bus(&bus, &app->bus);
    if (err == ESP_OK) {
        err = i2c_master_bus_add_device(app->bus, &device, &app->display);
    }
    if (err == ESP_OK) {
        const sh1106_t driver = display_driver(app, settings);
        err = sh1106_init(&driver) ? ESP_OK : ESP_FAIL;
        app->repaint = true;
    }
    if (err != ESP_OK) {
        display_stop(app);
    }
    return err;
}

static void encoder_edge(void *context)
{
    panel_app_t *app = context;
    portENTER_CRITICAL_ISR(&app->gpio_lock);
    panel_encoder_rotation_edge(&app->rotation, gpio_get_level(app->encoder_clk),
                                gpio_get_level(app->encoder_dt));
    portEXIT_CRITICAL_ISR(&app->gpio_lock);
}

static void encoder_stop(panel_app_t *app)
{
    if (app->encoder_ready) {
        gpio_isr_handler_remove(app->encoder_clk);
        gpio_isr_handler_remove(app->encoder_dt);
        app->encoder_ready = false;
    }
}

static esp_err_t encoder_start(panel_app_t *app, const panel_settings_t *settings)
{
    if (!settings->encoder_enabled) {
        return ESP_OK;
    }
    const panel_pins_t *pins = &settings->pins;
    const gpio_config_t input = {
        .pin_bit_mask = (UINT64_C(1) << pins->button) | (UINT64_C(1) << pins->dt) |
                        (UINT64_C(1) << pins->clk),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&input);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    app->encoder_clk = pins->clk;
    app->encoder_dt = pins->dt;
    app->encoder_button = pins->button;
    app->encoder_options = settings->encoder;
    app->rotation = (panel_encoder_rotation_t){
        .phase = (gpio_get_level(pins->clk) << 1) | gpio_get_level(pins->dt),
        .steps_per_detent = (uint8_t)settings->encoder.steps_per_detent,
    };
    panel_encoder_init(&app->encoder, gpio_get_level(pins->button) == 0, now_ms());
    app->encoder_ready = true;
    err = gpio_isr_handler_add(pins->clk, encoder_edge, app);
    if (err == ESP_OK) {
        err = gpio_isr_handler_add(pins->dt, encoder_edge, app);
    }
    if (err == ESP_OK) {
        err = gpio_set_intr_type(pins->clk, GPIO_INTR_ANYEDGE);
    }
    if (err == ESP_OK) {
        err = gpio_set_intr_type(pins->dt, GPIO_INTR_ANYEDGE);
    }
    if (err != ESP_OK) {
        encoder_stop(app);
    }
    return err;
}

static void emit_action(void *context, const char *action)
{
    panel_app_t *app = context;
    if (pu_client_is_connected(app->client)) {
        (void)xQueueSend(app->actions, &action, 0);
    }
}

static void scan_encoder(panel_app_t *app)
{
    if (!app->encoder_ready) {
        return;
    }
    portENTER_CRITICAL(&app->gpio_lock);
    const panel_encoder_turns_t turns = app->rotation.turns;
    app->rotation.turns = (panel_encoder_turns_t){0};
    portEXIT_CRITICAL(&app->gpio_lock);
    panel_encoder_poll(&app->encoder, &app->encoder_options, turns,
                       gpio_get_level(app->encoder_button) == 0, now_ms(), emit_action, app);
}

static void publish_actions(void *context)
{
    panel_app_t *app = context;
    for (;;) {
        const char *action;
        if (xQueueReceive(app->actions, &action, portMAX_DELAY) == pdTRUE &&
            pu_client_is_connected(app->client)) {
            const esp_err_t err = pu_client_publish_to_topics(app->client, "encoder_action", action);
            if (err != ESP_OK) {
                panel_log(app->client, PU_LOG_DEBUG, "Encoder action publication failed: %s",
                          esp_err_to_name(err));
            }
        }
    }
}

static void reset_frame(panel_app_t *app, uint16_t width, uint16_t height)
{
    xSemaphoreTake(app->frame_lock, portMAX_DELAY);
    app->receive_width = width;
    app->receive_height = height;
    panel_frame_invalidate(&app->frames.frames[app->frames.newest]);
    app->frames.pending = 0;
    xSemaphoreGive(app->frame_lock);
}

static void on_config_reloaded(pu_client_t *client, bool env, bool topics, void *context)
{
    (void)client;
    (void)topics;
    panel_app_t *app = context;
    if (env) {
        atomic_store(&app->settings_changed, true);
        xTaskNotifyGive(app->task);
    }
}

static void on_input(pu_client_t *client, const char *key, const char *topic,
                     const uint8_t *payload, size_t length, void *context)
{
    (void)client;
    (void)key;
    (void)topic;
    panel_app_t *app = context;
    if (xSemaphoreTake(app->frame_lock, 0) != pdTRUE) {
        atomic_fetch_add_explicit(&app->busy_frames, 1, memory_order_relaxed);
        return;
    }
    const bool accepted = panel_frame_queue_receive(
        &app->frames, &app->input_stats, app->receive_width, app->receive_height,
        payload, length, (uint64_t)esp_timer_get_time());
    xSemaphoreGive(app->frame_lock);
    if (accepted) {
        xTaskNotifyGive(app->task);
    }
}

static bool next_frame(panel_app_t *app, const sh1106_t *display, panel_playout_t *playout,
                       sh1106_span_t spans[SH1106_MAX_PAGES], uint32_t *wait_us)
{
    xSemaphoreTake(app->frame_lock, portMAX_DELAY);
    const uint64_t now = (uint64_t)esp_timer_get_time();
    const unsigned slot = panel_frame_queue_oldest(&app->frames);
    const panel_frame_t *frame = &app->frames.frames[slot];
    *wait_us = app->frames.pending ? panel_playout_wait(
        playout, frame, app->frames.received_at[slot], now) : 0;
    const bool ready = app->frames.pending && *wait_us == 0;
    if (ready) {
        sh1106_stage(display, app->draw_pixels, frame->pixels, app->repaint, spans);
        panel_playout_start(playout, frame, now);
        app->repaint = false;
        --app->frames.pending;
    }
    xSemaphoreGive(app->frame_lock);
    return ready;
}

static void report_stream(panel_app_t *app, panel_output_stats_t *output)
{
    xSemaphoreTake(app->frame_lock, portMAX_DELAY);
    const panel_input_stats_t input = app->input_stats;
    app->input_stats = (panel_input_stats_t){0};
    xSemaphoreGive(app->frame_lock);
    const unsigned busy = atomic_exchange_explicit(&app->busy_frames, 0, memory_order_relaxed);
    if (input.accepted || input.rejected || busy || output->painted || output->failed) {
        panel_log(app->client, PU_LOG_DEBUG,
                  "Stream accepted=%u rejected=%u busy=%u skipped=%u replaced=%u gap=%ums",
                  input.accepted, input.rejected, busy, input.skipped, input.replaced, input.max_gap_ms);
        panel_log(app->client, PU_LOG_DEBUG, "Display painted=%u unchanged=%u failed=%u max=%uus",
                  output->painted, output->unchanged, output->failed, output->max_draw_us);
    }
    *output = (panel_output_stats_t){0};
}

static bool transport_mode_changed(const panel_app_t *app)
{
    char scheme[6] = "https";
    int64_t port = 1883;
    (void)pu_client_env_get_string(app->client, "PU_HTTP_TYPE", scheme, sizeof(scheme));
    (void)pu_client_env_get_int64(app->client, "PU_MQTT_PORT", &port);
    return (strcmp(scheme, "http") == 0) != app->boot.allow_http ||
           (port == 8883) != app->boot.mqtt_tls;
}

static bool same_settings(const panel_settings_t *a, const panel_settings_t *b)
{
    return a->width == b->width && a->height == b->height && a->address == b->address &&
           a->i2c_hz == b->i2c_hz && a->cpu_mhz == b->cpu_mhz &&
           a->pins.scl == b->pins.scl && a->pins.sda == b->pins.sda &&
           a->encoder_enabled == b->encoder_enabled && a->pins.button == b->pins.button &&
           a->pins.dt == b->pins.dt && a->pins.clk == b->pins.clk &&
           a->encoder.debounce_ms == b->encoder.debounce_ms &&
           a->encoder.double_click_ms == b->encoder.double_click_ms &&
           a->encoder.long_press_ms == b->encoder.long_press_ms &&
           a->encoder.steps_per_detent == b->encoder.steps_per_detent;
}

static void apply_settings(panel_app_t *app, panel_settings_t *current, uint32_t *next_display)
{
    panel_settings_t candidate;
    if (!read_settings(app->client, &candidate)) {
        panel_log(app->client, PU_LOG_ERROR, "Invalid display, CPU, or encoder configuration");
        return;
    }
    if (same_settings(current, &candidate)) {
        return;
    }
    if (current->cpu_mhz != candidate.cpu_mhz) {
        const esp_pm_config_t power = {.min_freq_mhz = candidate.cpu_mhz,
                                       .max_freq_mhz = candidate.cpu_mhz};
        const esp_err_t err = esp_pm_configure(&power);
        if (err != ESP_OK) {
            panel_log(app->client, PU_LOG_ERROR, "CPU frequency %d MHz is unavailable: %s",
                      candidate.cpu_mhz, esp_err_to_name(err));
            return;
        }
    }
    encoder_stop(app);
    display_stop(app);
    *current = candidate;
    reset_frame(app, current->width, current->height);
    xQueueReset(app->actions);
    const esp_err_t enc_err = encoder_start(app, current);
    if (enc_err != ESP_OK) {
        panel_log(app->client, PU_LOG_ERROR, "Encoder initialization failed: %s", esp_err_to_name(enc_err));
    }
    const esp_err_t display_err = display_start(app, current);
    *next_display = now_ms() + RETRY_DISPLAY_MS;
    if (display_err == ESP_OK) {
        panel_log(app->client, PU_LOG_INFO, "Display ready at %ux%u", current->width, current->height);
    } else {
        panel_log(app->client, PU_LOG_ERROR, "Display initialization failed: %s",
                  esp_err_to_name(display_err));
    }
}

static void run_panel(panel_app_t *app)
{
    panel_settings_t config = {0};
    panel_playout_t playout = {0};
    panel_output_stats_t output = {0};
    uint32_t next_display = 0;
    uint32_t next_report = now_ms() + STREAM_REPORT_MS;
    bool was_connected = false;
    bool ota_confirmed = false;
    for (;;) {
        if (atomic_exchange(&app->settings_changed, false)) {
            if (transport_mode_changed(app)) {
                panel_log(app->client, PU_LOG_CRITICAL, "Transport settings changed; restarting");
                esp_restart();
            }
            apply_settings(app, &config, &next_display);
        }
        const uint32_t now = now_ms();
        const pu_connection_state_t connection = pu_client_connection_state(app->client);
        const bool connected = connection == PU_CONNECTION_CONNECTED;
        if (was_connected && connection == PU_CONNECTION_DISCONNECTED) {
            reset_frame(app, config.width, config.height);
            xQueueReset(app->actions);
            playout = (panel_playout_t){0};
            was_connected = false;
        }
        was_connected |= connected;
        scan_encoder(app);
        if (!app->display && config.width && (int32_t)(now - next_display) >= 0) {
            next_display = now + RETRY_DISPLAY_MS;
            if (display_start(app, &config) == ESP_OK) {
                panel_log(app->client, PU_LOG_WARNING, "Display connection recovered");
            }
        }
        uint32_t wait_us = 0;
        if (app->display) {
            const sh1106_t driver = display_driver(app, &config);
            sh1106_span_t spans[SH1106_MAX_PAGES];
            if (next_frame(app, &driver, &playout, spans, &wait_us)) {
                const bool changed = panel_display_changed(spans, driver.height);
                const int64_t started = esp_timer_get_time();
                if (!changed) {
                    ++output.unchanged;
                } else if (sh1106_render(&driver, app->draw_pixels, spans)) {
                    ++output.painted;
                } else {
                    ++output.failed;
                    panel_log(app->client, PU_LOG_ERROR, "I2C transfer failed; retrying display");
                    display_stop(app);
                    next_display = now_ms() + RETRY_DISPLAY_MS;
                    xSemaphoreTake(app->frame_lock, portMAX_DELAY);
                    if (!app->frames.pending && app->frames.frames[app->frames.newest].initialized) {
                        app->frames.pending = 1;
                    }
                    xSemaphoreGive(app->frame_lock);
                }
                const unsigned elapsed = (unsigned)(esp_timer_get_time() - started);
                if (elapsed > output.max_draw_us) {
                    output.max_draw_us = elapsed;
                }
            }
        }
        if (connected && app->display && (!config.encoder_enabled || app->encoder_ready) && !ota_confirmed) {
            esp_ota_img_states_t state;
            const esp_partition_t *running = esp_ota_get_running_partition();
            if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
                const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
                if (err != ESP_OK) {
                    panel_log(app->client, PU_LOG_ERROR, "OTA confirmation failed: %s", esp_err_to_name(err));
                }
            }
            ota_confirmed = true;
        }
        if ((int32_t)(now - next_report) >= 0) {
            report_stream(app, &output);
            next_report = now + STREAM_REPORT_MS;
        }
        const uint32_t wait_ms = wait_us > 0 && wait_us < 10000 ? (wait_us + 999u) / 1000u : 10;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
    }
}

void app_main(void)
{
    static panel_app_t app = {.gpio_lock = portMUX_INITIALIZER_UNLOCKED};
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        err = panel_provision(&app.boot);
    }
    if (err != ESP_OK) {
        panel_log(NULL, PU_LOG_CRITICAL, "Provision a Pepeunit .env: %s", esp_err_to_name(err));
        return;
    }
    app.task = xTaskGetCurrentTaskHandle();
    app.frame_lock = xSemaphoreCreateMutex();
    app.actions = xQueueCreate(PANEL_ENCODER_ACTION_QUEUE, sizeof(const char *));
    if (!app.frame_lock || !app.actions) {
        panel_log(NULL, PU_LOG_CRITICAL, "Could not allocate panel synchronization");
        if (app.frame_lock) {
            vSemaphoreDelete(app.frame_lock);
        }
        if (app.actions) {
            vQueueDelete(app.actions);
        }
        return;
    }
    atomic_init(&app.settings_changed, true);
    atomic_init(&app.busy_frames, 0);
    pu_client_config_t sdk = PU_CLIENT_CONFIG_DEFAULT();
    sdk.nvs_partition = PANEL_NVS_PARTITION;
    sdk.nvs_namespace = PANEL_NVS_NAMESPACE;
    sdk.env_key = PANEL_ENV_KEY;
    sdk.env_max_bytes = PANEL_ENV_MAX_BYTES;
    sdk.manage_wifi = true;
    sdk.wifi_disable_power_save = true;
    sdk.allow_plain_http = app.boot.allow_http;
    sdk.mqtt_tls = app.boot.mqtt_tls;
    sdk.skip_same_version = false;
    sdk.mqtt_max_message_bytes = 4096;
    sdk.command_queue_length = 8;
    sdk.direct_input_key = "frame_stream";
    sdk.on_direct_input = on_input;
    sdk.callbacks = (pu_callbacks_t){
        .on_config_reloaded = on_config_reloaded, .context = &app,
    };
    err = pu_client_create(&sdk, &app.client);
    if (err == ESP_OK) {
        err = pu_client_start(app.client);
    }
    if (err == ESP_OK) {
        err = xTaskCreate(publish_actions, "panel_actions", 4096, &app, 3, NULL) == pdPASS
                  ? ESP_OK : ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) {
        run_panel(&app);
    }
    panel_log(NULL, PU_LOG_CRITICAL, "Panel client startup failed: %s", esp_err_to_name(err));
    if (app.client) {
        pu_client_destroy(app.client);
    }
    vSemaphoreDelete(app.frame_lock);
    vQueueDelete(app.actions);
}
