// SPDX-License-Identifier: AGPL-3.0-only
// ESP8266 transport adapted from Wi-Fi Relay (4932c1d).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "driver/rtc.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/apps/sntp.h"
#include "lwip/ip4_addr.h"
#include "mqtt_client.h"
#include "pu8266_config.h"
#include "pu8266_http.h"
#include "pu_documents.h"
#include "panel8266.h"
#include "pu8266_log.h"
#include "spi_flash.h"
#include "tcpip_adapter.h"

#define IP_READY BIT0
#define BROKER_CONNECTED BIT1
#define BROKER_DISCONNECTED BIT2
#define BROKER_READY BIT3
#define BROKER_ERROR BIT4
#define OTA_COMMAND_MAX 4096
#define WIFI_RETRY_MS 5000
#define MQTT_RETRY_MS 3000
#define MQTT_CONNECT_TIMEOUT_MS 12000
#define TOPIC_REFRESH_RETRY_MS 30000
#define TOPIC_REFRESH_MAX_RETRY_MS 300000
#define MIN_VALID_EPOCH UINT64_C(1577836800000)

typedef enum {
    TOPIC_FRAME,
    TOPIC_UPDATE,
    TOPIC_ENV,
    TOPIC_MAP,
    TOPIC_LOG_SYNC,
    TOPIC_RESET,
    TOPIC_ENCODER,
    TOPIC_STATE,
    TOPIC_LOG,
    TOPIC_COUNT,
} topic_t;

typedef struct {
    char address[170];
    int qos;
} topic_entry_t;

typedef struct {
    topic_t topic;
    size_t length;
    size_t received;
    uint8_t data[];
} message_t;

static const char *const names[TOPIC_COUNT] = {
    [TOPIC_FRAME] = "frame_stream",
    [TOPIC_UPDATE] = "update",
    [TOPIC_ENV] = "env_update",
    [TOPIC_MAP] = "io_topics_update",
    [TOPIC_LOG_SYNC] = "log_sync",
    [TOPIC_RESET] = "reset",
    [TOPIC_ENCODER] = "encoder_action",
    [TOPIC_STATE] = "state",
    [TOPIC_LOG] = "log",
};
static const char *TAG = "panel_sh1106";
static EventGroupHandle_t connection_events;
static QueueHandle_t network_commands, subscribe_acks;
static TaskHandle_t network_task;
static pu8266_config_t settings;
static topic_entry_t topics[TOPIC_COUNT];
static esp_mqtt_client_handle_t mqtt;
static bool subscriptions_ready;
static bool have_topics;
static message_t *fragment;
static uint8_t *frame_packet;
static size_t frame_length, frame_received;
static bool reload_topics;
static bool rest_topics_failed;
static char *pending_dotenv;
static size_t pending_length;
static uint64_t pending_until;
static uint64_t started_at_ms;

static uint64_t monotonic_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

static uint64_t epoch_ms(void)
{
    struct timeval now;
    if (gettimeofday(&now, NULL) != 0 || now.tv_sec <= 0) return 0;
    uint64_t millis = (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_usec / 1000;
    return millis >= MIN_VALID_EPOCH ? millis : 0;
}

static bool broker_attached(void)
{
    EventBits_t bits = xEventGroupGetBits(connection_events);
    return (bits & (IP_READY | BROKER_CONNECTED | BROKER_DISCONNECTED)) ==
           (IP_READY | BROKER_CONNECTED);
}

static bool broker_ready(void)
{
    EventBits_t bits = xEventGroupGetBits(connection_events);
    return (bits & (IP_READY | BROKER_READY | BROKER_DISCONNECTED)) ==
           (IP_READY | BROKER_READY);
}

static int publish(topic_t topic, const char *payload)
{
    if (!subscriptions_ready || mqtt == NULL || !topics[topic].address[0] ||
        !broker_ready()) return -1;
    return esp_mqtt_client_publish(mqtt, topics[topic].address, payload, 0,
                                   topics[topic].qos, false);
}

static int publish_logs(const char *payload)
{
    return publish(TOPIC_LOG, payload);
}

static void flush_logs(void)
{
    pu8266_log_console();
    pu8266_log_publish(false, subscriptions_ready ? publish_logs : NULL, NULL);
}

static void apply_log_settings(void)
{
    pu8266_log_configure(settings.log_minimum, settings.log_limit);
}

static void restart(const char *reason)
{
    pu8266_log(PU8266_LOG_CRITICAL, TAG, "%s; restarting device", reason);
    flush_logs();
    esp_restart();
}

static void wifi_event(void *context, esp_event_base_t base, int32_t id, void *data)
{
    (void)context;
    (void)data;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(connection_events, IP_READY);
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(connection_events, IP_READY | BROKER_READY);
        xEventGroupSetBits(connection_events, BROKER_DISCONNECTED);
    }
}

static esp_err_t wifi_configure(const pu8266_config_t *config)
{
    wifi_config_t wifi = {0};
    memcpy(wifi.sta.ssid, config->ssid, strlen(config->ssid));
    memcpy(wifi.sta.password, config->password, strlen(config->password));
    if (*config->password) wifi.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    return esp_wifi_set_config(ESP_IF_WIFI_STA, &wifi);
}

static esp_err_t start_wifi(void)
{
    tcpip_adapter_init();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err;
    if ((err = esp_event_loop_create_default()) != ESP_OK ||
        (err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL)) != ESP_OK ||
        (err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL)) != ESP_OK ||
        (err = esp_wifi_init(&init)) != ESP_OK ||
        (err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK ||
        (err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK ||
        (err = wifi_configure(&settings)) != ESP_OK ||
        (err = esp_wifi_start()) != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) {
        pu8266_log(PU8266_LOG_WARNING, "wifi", "Could not disable modem sleep: %s",
                   esp_err_to_name(err));
    }
    return ESP_OK;
}

static topic_t input_topic(const char *address, int length)
{
    if (address && length > 0) {
        for (topic_t topic = TOPIC_FRAME; topic <= TOPIC_RESET; ++topic) {
            if (strlen(topics[topic].address) == (size_t)length &&
                memcmp(address, topics[topic].address, length) == 0) return topic;
        }
    }
    return TOPIC_COUNT;
}

static bool valid_fragment(esp_mqtt_event_handle_t event, size_t length, size_t received)
{
    return event->current_data_offset >= 0 && (size_t)event->current_data_offset == received &&
           event->data_len >= 0 && (size_t)event->data_len <= length - received &&
           (!event->data_len || event->data != NULL);
}

static void mqtt_data(esp_mqtt_event_handle_t event)
{
    if (event->current_data_offset == 0) {
        free(fragment);
        fragment = NULL;
        frame_length = frame_received = 0;
        if (!broker_attached()) return;

        topic_t topic = input_topic(event->topic, event->topic_len);
        if (topic == TOPIC_COUNT) return;
        if (event->total_data_len <= 0) return;
        size_t length = (size_t)event->total_data_len;
        if (topic == TOPIC_FRAME) {
            if (length > PANEL_FRAME_PACKET_MAX) return;
            if (event->data_len == event->total_data_len && event->data) {
                panel8266_receive((const uint8_t *)event->data, length);
                return;
            }
            if (frame_packet) frame_length = length;
        } else if (length <= (topic == TOPIC_UPDATE ? OTA_COMMAND_MAX : 256)) {
            pu8266_log(PU8266_LOG_DEBUG, "mqtt", "Input received: %s (%d bytes)",
                       names[topic], event->total_data_len);
            fragment = malloc(sizeof(*fragment) + length + 1);
            if (fragment != NULL) {
                *fragment = (message_t){.topic = topic, .length = length};
            } else {
                pu8266_log(PU8266_LOG_WARNING, "mqtt", "Could not buffer MQTT input %s", names[topic]);
            }
        }
    }

    if (frame_length) {
        if (!valid_fragment(event, frame_length, frame_received)) {
            frame_length = 0;
            return;
        }
        if (event->data_len) memcpy(frame_packet + frame_received, event->data, event->data_len);
        frame_received += event->data_len;
        if (frame_received == frame_length) {
            if (broker_attached()) panel8266_receive(frame_packet, frame_length);
            frame_length = 0;
        }
        return;
    }

    if (fragment == NULL) return;
    if (!valid_fragment(event, fragment->length, fragment->received)) {
        free(fragment);
        fragment = NULL;
        return;
    }
    if (event->data_len) memcpy(fragment->data + fragment->received, event->data, event->data_len);
    fragment->received += event->data_len;
    if (fragment->received == fragment->length) {
        fragment->data[fragment->length] = 0;
        if (xQueueSend(network_commands, &fragment, 0) != pdTRUE) {
            pu8266_log(PU8266_LOG_WARNING, "mqtt", "MQTT input queue full: %s", names[fragment->topic]);
            free(fragment);
        } else {
            xTaskNotifyGive(network_task);
        }
        fragment = NULL;
    }
}

static esp_err_t mqtt_event(esp_mqtt_event_handle_t event)
{
    if (event->event_id == MQTT_EVENT_CONNECTED) {
        xEventGroupSetBits(connection_events, BROKER_CONNECTED);
    } else if (event->event_id == MQTT_EVENT_DISCONNECTED) {
        xEventGroupClearBits(connection_events, BROKER_READY);
        xEventGroupSetBits(connection_events, BROKER_DISCONNECTED);
    } else if (event->event_id == MQTT_EVENT_ERROR) {
        xEventGroupSetBits(connection_events, BROKER_ERROR);
    } else if (event->event_id == MQTT_EVENT_SUBSCRIBED) {
        (void)xQueueSend(subscribe_acks, &event->msg_id, 0);
    } else if (event->event_id == MQTT_EVENT_DATA) {
        mqtt_data(event);
    }
    if (event->event_id != MQTT_EVENT_DATA) {
        xTaskNotifyGive(network_task);
    }
    return ESP_OK;
}

static void mqtt_stop(void)
{
    subscriptions_ready = false;
    xEventGroupClearBits(connection_events, BROKER_CONNECTED | BROKER_READY);
    if (mqtt != NULL) {
        /* The ESP8266 SDK destroy routine stops and joins the task itself. */
        (void)esp_mqtt_client_destroy(mqtt);
        mqtt = NULL;
    }
    xEventGroupClearBits(connection_events, BROKER_CONNECTED | BROKER_DISCONNECTED |
                        BROKER_READY | BROKER_ERROR);
    xQueueReset(subscribe_acks);
    free(fragment);
    fragment = NULL;
    message_t *message;
    while (xQueueReceive(network_commands, &message, 0) == pdTRUE) free(message);
    free(frame_packet);
    frame_packet = NULL;
    frame_length = 0;
    panel8266_disconnect();
}

static bool topics_apply(const char *yaml, size_t length)
{
    cJSON *map = pu_topics_parse(yaml, length);
    if (!map) return false;
    struct {
        const char *address;
        int qos;
    } candidate[TOPIC_COUNT];
    for (topic_t i = TOPIC_FRAME; i < TOPIC_COUNT; ++i) {
        cJSON *section = cJSON_GetObjectItemCaseSensitive(map, i <= TOPIC_RESET ? "input" : "output");
        cJSON *entry = cJSON_GetObjectItemCaseSensitive(section, names[i]);
        cJSON *address = cJSON_GetObjectItemCaseSensitive(entry, "topic");
        cJSON *qos = cJSON_GetObjectItemCaseSensitive(entry, "qos");
        if (!cJSON_IsString(address) || strlen(address->valuestring) >= sizeof(topics[i].address)) {
            cJSON_Delete(map);
            return false;
        }
        candidate[i].address = address->valuestring;
        candidate[i].qos = cJSON_IsNumber(qos) ? qos->valueint : 0;
    }
    /* Fetching runs with MQTT stopped. Keep the old map until all entries validate. */
    for (topic_t i = TOPIC_FRAME; i < TOPIC_COUNT; ++i) {
        strcpy(topics[i].address, candidate[i].address);
        topics[i].qos = candidate[i].qos;
    }
    cJSON_Delete(map);
    have_topics = true;
    return true;
}

static bool topics_fetch(void)
{
    char *yaml = NULL;
    size_t length = 0;
    pu8266_log(PU8266_LOG_DEBUG, "rest", "Downloading io_topics.yml from Pepeunit");
    esp_err_t err = pu8266_http_get(&settings, "topics", "application/yaml",
                                   PU8266_TOPICS_LIMIT, 0, &yaml, &length);
    bool refreshed = err == ESP_OK && topics_apply(yaml, length);
    free(yaml);
    if (refreshed) {
        pu8266_log(PU8266_LOG_INFO, "rest", "Pepeunit REST reachable; io_topics.yml loaded");
    } else if (err == ESP_OK) {
        pu8266_log(rest_topics_failed ? PU8266_LOG_DEBUG : PU8266_LOG_ERROR,
                  "rest", "Downloaded io_topics.yml is invalid");
    } else {
        pu8266_log(rest_topics_failed ? PU8266_LOG_DEBUG : PU8266_LOG_ERROR,
                  "rest", "Could not download io_topics.yml: %s", esp_err_to_name(err));
    }
    rest_topics_failed = !refreshed;
    return refreshed;
}

static bool mqtt_start(void)
{
    bool secure = pu8266_mqtt_tls(&settings);
    pu8266_log(PU8266_LOG_DEBUG, "mqtt", "Starting MQTT connection (%s)", secure ? "TLS" : "TCP");
    if (secure && !pu8266_tls_prepare()) {
        pu8266_log(PU8266_LOG_ERROR, "mqtt", "MQTT TLS roots could not be loaded");
        return false;
    }

    xEventGroupClearBits(connection_events, BROKER_CONNECTED | BROKER_DISCONNECTED |
                        BROKER_READY | BROKER_ERROR);
    esp_mqtt_client_config_t config = {
        .event_handle = mqtt_event,
        .host = settings.broker,
        .port = settings.broker_port,
        .username = settings.token,
        .password = "",
        .client_id = settings.uuid,
        .keepalive = settings.keepalive,
        .use_global_ca_store = secure,
        .transport = secure ? MQTT_TRANSPORT_OVER_SSL : MQTT_TRANSPORT_OVER_TCP,
        .disable_auto_reconnect = true,
        .buffer_size = 768,
        .task_stack = 4096,
    };
    frame_packet = malloc(PANEL_FRAME_PACKET_MAX);
    if (frame_packet == NULL) {
        pu8266_log(PU8266_LOG_WARNING, "mqtt", "Not enough memory for MQTT frame reception");
        return false;
    }
    mqtt = esp_mqtt_client_init(&config);
    if (mqtt == NULL || esp_mqtt_client_start(mqtt) != ESP_OK) {
        pu8266_log(PU8266_LOG_WARNING, "mqtt", "MQTT client could not start");
        mqtt_stop();
        return false;
    }
    return true;
}

static bool subscribe(void)
{
    int subscriptions[TOPIC_RESET + 1];
    for (topic_t i = TOPIC_FRAME; i <= TOPIC_RESET; ++i) {
        subscriptions[i] = esp_mqtt_client_subscribe(mqtt, topics[i].address, topics[i].qos);
        if (subscriptions[i] < 0) {
            pu8266_log(PU8266_LOG_WARNING, "mqtt", "MQTT subscribe failed: %s (QoS %d)", names[i], topics[i].qos);
            return false;
        }
    }

    unsigned pending = (1u << (TOPIC_RESET + 1)) - 1;
    uint64_t deadline = monotonic_ms() + 4000;
    while (pending && monotonic_ms() < deadline &&
           !(xEventGroupGetBits(connection_events) & BROKER_DISCONNECTED)) {
        int acknowledged;
        if (xQueueReceive(subscribe_acks, &acknowledged, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (topic_t i = TOPIC_FRAME; i <= TOPIC_RESET; ++i) {
                if (subscriptions[i] == acknowledged) pending &= ~(1u << i);
            }
        }
    }
    if (pending) {
        for (topic_t i = TOPIC_FRAME; i <= TOPIC_RESET; ++i) {
            if (pending & (1u << i)) pu8266_log(PU8266_LOG_WARNING, "mqtt", "MQTT SUBACK missing: %s", names[i]);
        }
    }
    return pending == 0 && broker_attached();
}

static bool add_unsigned_json(cJSON *object, const char *key, uint64_t value)
{
    /* The ESP8266 nano formatter omits the digits when cJSON prints a double. */
    char decimal[sizeof("18446744073709551615")];
    char *digits = decimal + sizeof(decimal) - 1;
    *digits = '\0';
    do {
        *--digits = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);

    cJSON *number = cJSON_CreateRaw(digits);
    if (number == NULL) return false;
    cJSON_AddItemToObject(object, key, number);
    if (cJSON_GetObjectItemCaseSensitive(object, key) == number) return true;
    cJSON_Delete(number);
    return false;
}

static bool add_ip_address(cJSON *network, const char *key, const ip4_addr_t *ip)
{
    if (ip->addr == 0) return true;
    char address[16];
    return ip4addr_ntoa_r(ip, address, sizeof(address)) != NULL &&
           cJSON_AddStringToObject(network, key, address) != NULL;
}

static bool add_network_state(cJSON *state)
{
    tcpip_adapter_ip_info_t info;
    if (!(xEventGroupGetBits(connection_events) & IP_READY) ||
        tcpip_adapter_get_ip_info(TCPIP_ADAPTER_IF_STA, &info) != ESP_OK ||
        info.ip.addr == 0) {
        return true;
    }
    cJSON *network = cJSON_AddObjectToObject(state, "network");
    return network && add_ip_address(network, "ip", &info.ip) &&
           add_ip_address(network, "netmask", &info.netmask) &&
           add_ip_address(network, "gateway", &info.gw);
}

static void report_state(void)
{
    cJSON *state = cJSON_CreateObject();
    if (state == NULL) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Could not allocate state report");
        return;
    }
    cJSON *time = cJSON_AddObjectToObject(state, "time");
    cJSON *memory = cJSON_AddObjectToObject(state, "memory");
    cJSON *cpu = cJSON_AddObjectToObject(state, "cpu");
    uint64_t now = epoch_ms();
    size_t flash_size = spi_flash_get_chip_size();
    uint32_t hz = 0;
    switch (rtc_clk_cpu_freq_get()) {
    case RTC_CPU_FREQ_80M: hz = 80000000; break;
    case RTC_CPU_FREQ_160M: hz = 160000000; break;
    }
    bool valid = time && memory && cpu &&
                 cJSON_AddStringToObject(state, "pu_tag_version", settings.tag) &&
                 add_unsigned_json(time, "uptime", monotonic_ms() - started_at_ms) &&
                 (!now || add_unsigned_json(time, "current_datetime", now)) &&
                 add_unsigned_json(memory, "ram_free", esp_get_free_heap_size()) &&
                 (!flash_size || add_unsigned_json(memory, "flash_size", flash_size)) &&
                 (!hz || add_unsigned_json(cpu, "frequency", hz)) &&
                 add_unsigned_json(cpu, "cores", 1) && add_network_state(state);
    char *payload = valid ? cJSON_PrintUnformatted(state) : NULL;
    if (payload == NULL) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Could not encode state report");
    } else if (publish(TOPIC_STATE, payload) < 0) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Could not publish state report");
    }
    free(payload);
    cJSON_Delete(state);
}

static bool settings_refresh(void)
{
    char *dotenv = NULL;
    size_t length;
    pu8266_config_t next = {0};
    esp_err_t err = pu8266_http_get(&settings, "env", "text/plain", PU8266_ENV_LIMIT,
                                   0, &dotenv, &length);
    if (err != ESP_OK) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Could not download Unit environment: %s", esp_err_to_name(err));
        return false;
    }
    char *retagged = pu8266_config_keep_tag(dotenv, settings.tag, &length);
    free(dotenv);
    if (retagged == NULL) return false;
    bool okay = pu8266_config_parse(retagged, length, &next) &&
                strcmp(settings.uuid, next.uuid) == 0;
    if (!okay) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Downloaded Unit environment is invalid or belongs to another Unit");
        free(retagged);
        pu8266_config_free(&next);
        return false;
    }
    bool wifi_changed = strcmp(settings.ssid, next.ssid) != 0 ||
                        strcmp(settings.password, next.password) != 0;
    bool identity_changed = strcmp(settings.origin, next.origin) != 0 ||
                            strcmp(settings.token, next.token) != 0;
    bool transport_changed = wifi_changed || identity_changed ||
                             strcmp(settings.broker, next.broker) != 0 ||
                             settings.broker_port != next.broker_port ||
                             settings.keepalive != next.keepalive;
    if (wifi_changed) {
        (void)esp_wifi_disconnect();
        xEventGroupClearBits(connection_events, IP_READY);
        if (wifi_configure(&next) != ESP_OK) {
            (void)wifi_configure(&settings);
            (void)esp_wifi_connect();
            free(retagged);
            pu8266_config_free(&next);
            return false;
        }
    }
    if (!transport_changed) {
        err = pu8266_config_save(retagged, length);
        if (err != ESP_OK) {
            pu8266_log(PU8266_LOG_WARNING, TAG, "Could not save Unit environment: %s", esp_err_to_name(err));
            free(retagged);
            pu8266_config_free(&next);
            return false;
        }
    }
    if (wifi_changed) (void)esp_wifi_connect();
    pu8266_config_free(&settings);
    settings = next;
    apply_log_settings();
    if (transport_changed) {
        pending_dotenv = retagged;
        pending_length = length;
        pending_until = monotonic_ms() + 45000;
        if (identity_changed) {
            have_topics = false;
            reload_topics = true;
        }
        pu8266_log(PU8266_LOG_INFO, TAG, "New Unit environment will be saved after MQTT reconnects");
    } else {
        free(retagged);
        panel8266_configure(&settings.panel);
        pu8266_log(PU8266_LOG_INFO, TAG, "Unit environment saved and applied");
    }
    return true;
}

static void restore_settings(void)
{
    mqtt_stop();
    pu8266_config_t previous = {0};
    if (pu8266_config_load(&previous) != ESP_OK) {
        restart("Could not reload the last saved environment");
        return;
    }
    (void)esp_wifi_disconnect();
    xEventGroupClearBits(connection_events, IP_READY);
    if (wifi_configure(&previous) == ESP_OK) (void)esp_wifi_connect();
    pu8266_config_free(&settings);
    settings = previous;
    apply_log_settings();
    have_topics = false;
    free(pending_dotenv);
    pending_dotenv = NULL;
    pu8266_log(PU8266_LOG_WARNING, TAG, "New connection settings failed; restored last saved .env");
}

static bool confirm_settings(void)
{
    if (pending_dotenv == NULL) return true;
    if (pu8266_config_save(pending_dotenv, pending_length) != ESP_OK) {
        restore_settings();
        return false;
    }
    free(pending_dotenv);
    pending_dotenv = NULL;
    panel8266_configure(&settings.panel);
    pu8266_log(PU8266_LOG_INFO, TAG, "Unit environment saved after confirming the new connection");
    return true;
}

/* Owns the command object and keeps only the fields needed by the current phase. */
static bool update(cJSON *command)
{
    cJSON *version = cJSON_GetObjectItemCaseSensitive(command, "pu_tag_version");
    cJSON *asset = cJSON_GetObjectItemCaseSensitive(command, "asset_url");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(command, "asset_name");
    if (!cJSON_IsString(version) || !cJSON_IsString(asset) || !cJSON_IsString(name) ||
        !*version->valuestring || !*name->valuestring || strlen(asset->valuestring) > 2048) {
        cJSON_Delete(command);
        return false;
    }
    cJSON_DetachItemViaPointer(command, version);
    cJSON_DetachItemViaPointer(command, asset);
    cJSON_Delete(command);

    pu8266_log(PU8266_LOG_INFO, "ota", "Downloading and verifying firmware for the %s tag",
             strcmp(settings.tag, version->valuestring) == 0 ? "installed" : "selected");
    pu8266_log_console();
    const esp_partition_t *partition;
    esp_err_t err = pu8266_http_download_firmware(&settings, asset->valuestring, &partition);
    cJSON_Delete(asset);
    if (err != ESP_OK) {
        pu8266_log(PU8266_LOG_ERROR, "ota", "Firmware download or verification failed: %s", esp_err_to_name(err));
        cJSON_Delete(version);
        return false;
    }

    /* The asset's TLS stream is closed before allocating the downloaded environment. */
    pu8266_log(PU8266_LOG_INFO, "ota", "Firmware verified; downloading the selected environment");
    pu8266_log_console();
    char *dotenv = NULL;
    size_t length = 0;
    pu8266_config_t next = {0};
    err = pu8266_http_get(&settings, "env", "text/plain", PU8266_ENV_LIMIT,
                         sizeof(uint32_t), &dotenv, &length);
    if (err != ESP_OK) {
        pu8266_log(PU8266_LOG_WARNING, "ota", "Could not download the selected environment: %s", esp_err_to_name(err));
    } else if (!pu8266_config_parse(dotenv + sizeof(uint32_t), length, &next) ||
               strcmp(settings.uuid, next.uuid) != 0 ||
               strcmp(next.tag, version->valuestring) != 0) {
        pu8266_log(PU8266_LOG_WARNING, "ota", "Environment does not match the Unit and requested tag");
        err = ESP_ERR_INVALID_RESPONSE;
    }
    pu8266_config_free(&next);
    cJSON_Delete(version);
    if (err == ESP_OK) {
        err = pu8266_config_stage(dotenv, length, partition->address);
        if (err != ESP_OK) pu8266_log(PU8266_LOG_ERROR, "ota", "Could not stage environment: %s", esp_err_to_name(err));
    }
    free(dotenv);
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(partition);
        if (err != ESP_OK) pu8266_log(PU8266_LOG_ERROR, "ota", "Could not select boot partition: %s", esp_err_to_name(err));
    }
    if (err == ESP_OK) {
        restart("OTA staged for the selected firmware");
    }
    return err == ESP_OK;
}

static void command_apply(message_t *message)
{
    static const char *const commands[] = {
        [TOPIC_UPDATE] = "Update", [TOPIC_ENV] = "EnvUpdate", [TOPIC_MAP] = "IOTopicsUpdate",
        [TOPIC_LOG_SYNC] = "LogSync", [TOPIC_RESET] = "Reset",
    };
    topic_t topic = message->topic;
    const char *name = names[topic];
    if (!pu_text_valid((const char *)message->data, message->length)) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Invalid text on MQTT input %s", name);
        free(message);
        return;
    }
    cJSON *payload = cJSON_ParseWithOpts((const char *)message->data, NULL, true);
    free(message);
    const cJSON *command = cJSON_GetObjectItemCaseSensitive(payload, "command");
    if (!cJSON_IsObject(payload) || !cJSON_IsString(command) ||
        strcmp(command->valuestring, commands[topic]) != 0) {
        pu8266_log(PU8266_LOG_WARNING, TAG, "Invalid command on MQTT input %s", name);
        cJSON_Delete(payload);
        return;
    }
    pu8266_log(PU8266_LOG_INFO, TAG, "Received Pepeunit command: %s", name);
    bool success = true;
    switch (topic) {
    case TOPIC_UPDATE:
    case TOPIC_ENV:
        if (pending_dotenv != NULL) {
            pu8266_log(PU8266_LOG_WARNING, TAG, "Cannot run %s while verifying new connection settings", name);
            break;
        }
        /* Release MQTT transport memory before opening HTTPS on ESP8266. */
        flush_logs();
        mqtt_stop();
        if (topic == TOPIC_UPDATE) {
            success = update(payload);
            payload = NULL;
        } else {
            success = settings_refresh();
        }
        break;
    case TOPIC_MAP:
        reload_topics = true;
        flush_logs();
        mqtt_stop();
        break;
    case TOPIC_LOG_SYNC:
        if (subscriptions_ready) {
            unsigned sent = 0;
            success = pu8266_log_publish(true, publish_logs, &sent);
            if (success) pu8266_log(PU8266_LOG_INFO, TAG, "Log sync sent %u stored entries", sent);
        } else {
            success = false;
        }
        break;
    case TOPIC_RESET:
        restart("Reset command accepted");
        break;
    default:
        success = false;
        break;
    }
    cJSON_Delete(payload);
    if (!success) pu8266_log(PU8266_LOG_WARNING, TAG, "Pepeunit command failed: %s", name);
}

static void run_network(void)
{
    uint64_t wifi_attempt = 0, broker_attempt = 0, topics_attempt = 0;
    uint64_t broker_started = 0, next_state = 0;
    uint32_t topic_retry_ms = TOPIC_REFRESH_RETRY_MS;
    bool sntp_started = false, had_ip = false, waiting_for_clock = false;
    bool current_topics = false, mqtt_failed = false;
    for (;;) {
        uint64_t now = monotonic_ms();
        if (reload_topics) {
            reload_topics = false;
            current_topics = false;
            broker_attempt = topics_attempt = now;
            topic_retry_ms = TOPIC_REFRESH_RETRY_MS;
        }
        if (pending_dotenv != NULL && now >= pending_until) {
            restore_settings();
            current_topics = false;
            topics_attempt = now;
            broker_attempt = now + 1000;
        }
        EventBits_t bits = xEventGroupGetBits(connection_events);
        bool ip_ready = (bits & IP_READY) != 0;
        if (ip_ready != had_ip) {
            if (ip_ready) {
                pu8266_log(PU8266_LOG_INFO, "wifi", "Wi-Fi connected; station has an IP address");
                broker_attempt = topics_attempt = now;
            } else {
                pu8266_log(PU8266_LOG_ERROR, "wifi", "Wi-Fi connection lost; waiting to reconnect");
                wifi_attempt = now;
                current_topics = false;
            }
            had_ip = ip_ready;
        }
        if (!ip_ready) {
            if (mqtt != NULL) mqtt_stop();
            if (now >= wifi_attempt) {
                esp_err_t err = esp_wifi_connect();
                if (err == ESP_OK) pu8266_log(PU8266_LOG_DEBUG, "wifi", "Wi-Fi connection requested");
                else pu8266_log(PU8266_LOG_DEBUG, "wifi", "Wi-Fi connect request: %s", esp_err_to_name(err));
                wifi_attempt = now + WIFI_RETRY_MS;
            }
        } else {
            if (!sntp_started) {
                sntp_setoperatingmode(SNTP_OPMODE_POLL);
                sntp_setservername(0, "pool.ntp.org");
                sntp_init();
                sntp_started = true;
            }
            bool clock_required = strncmp(settings.origin, "http://", 7) != 0 ||
                                  pu8266_mqtt_tls(&settings);
            bool waiting = clock_required && epoch_ms() == 0;
            if (waiting != waiting_for_clock) {
                if (waiting) pu8266_log(PU8266_LOG_INFO, "clock", "Waiting for SNTP time before TLS");
                else if (epoch_ms()) pu8266_log(PU8266_LOG_INFO, "clock", "SNTP time synchronized; TLS can start");
                waiting_for_clock = waiting;
            }
            if (mqtt != NULL && ((bits & (BROKER_DISCONNECTED | BROKER_ERROR)) ||
                (!subscriptions_ready && now - broker_started > MQTT_CONNECT_TIMEOUT_MS))) {
                const char *reason = (bits & BROKER_DISCONNECTED) ? "disconnected" :
                    (bits & BROKER_ERROR) ? "transport failed" : "connection timed out";
                pu8266_log(mqtt_failed ? PU8266_LOG_DEBUG : PU8266_LOG_ERROR,
                          "mqtt", "MQTT %s; reconnect scheduled", reason);
                mqtt_failed = true;
                if (subscriptions_ready) {
                    current_topics = false;
                    topics_attempt = now;
                }
                mqtt_stop();
                broker_attempt = monotonic_ms() + MQTT_RETRY_MS;
            }
            if (mqtt == NULL && now >= broker_attempt && !waiting) {
                if ((!current_topics || !have_topics) && now >= topics_attempt) {
                    current_topics = topics_fetch();
                    if (current_topics) topic_retry_ms = TOPIC_REFRESH_RETRY_MS;
                    topics_attempt = monotonic_ms() +
                        (have_topics ? topic_retry_ms : WIFI_RETRY_MS);
                    if (!current_topics && have_topics) {
                        uint32_t next = topic_retry_ms * 2;
                        topic_retry_ms = next < TOPIC_REFRESH_MAX_RETRY_MS
                            ? next : TOPIC_REFRESH_MAX_RETRY_MS;
                    }
                }
                if (have_topics && (xEventGroupGetBits(connection_events) & IP_READY) &&
                    mqtt_start()) {
                    broker_started = monotonic_ms();
                } else {
                    broker_attempt = monotonic_ms() + MQTT_RETRY_MS;
                }
            }
            if (mqtt != NULL && !subscriptions_ready && broker_attached()) {
                pu8266_log(PU8266_LOG_INFO, "mqtt", "MQTT broker accepted connection; subscribing to inputs");
                subscriptions_ready = subscribe() && confirm_settings();
                if (!subscriptions_ready) {
                    pu8266_log(mqtt_failed ? PU8266_LOG_DEBUG : PU8266_LOG_ERROR,
                              "mqtt", "MQTT subscriptions unavailable; reconnect scheduled");
                    mqtt_failed = true;
                    mqtt_stop();
                    broker_attempt = monotonic_ms() + MQTT_RETRY_MS;
                } else {
                    mqtt_failed = false;
                    panel8266_connect();
                    xEventGroupSetBits(connection_events, BROKER_READY);
                    next_state = monotonic_ms();
                    pu8266_log(PU8266_LOG_INFO, "mqtt", "MQTT ready; received %u subscription acknowledgements%s",
                              (unsigned)(TOPIC_RESET + 1), current_topics ? "" : " using cached topics");
                }
            }

            now = monotonic_ms();
            if (subscriptions_ready && now >= next_state) {
                report_state();
                next_state = now + (uint64_t)settings.state_interval * 1000;
            }
            const char *action;
            while (subscriptions_ready && (action = panel8266_next_action()) != NULL) {
                if (publish(TOPIC_ENCODER, action) < 0) break;
            }
            if (subscriptions_ready && !current_topics && now >= topics_attempt) {
                pu8266_log(PU8266_LOG_DEBUG, "rest", "Retrying the Pepeunit topic map download");
                mqtt_stop();
                broker_attempt = now;
            }
        }

        flush_logs();
        message_t *message = NULL;
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        if (xQueueReceive(network_commands, &message, 0) == pdTRUE) {
            if (subscriptions_ready && broker_attached()) command_apply(message);
            else free(message);
        }
    }
}

static esp_err_t initialize_panel(void)
{
    network_task = xTaskGetCurrentTaskHandle();
    connection_events = xEventGroupCreate();
    network_commands = xQueueCreate(3, sizeof(message_t *));
    subscribe_acks = xQueueCreate(TOPIC_RESET + 1, sizeof(int));
    if (!connection_events || !network_commands || !subscribe_acks) return ESP_ERR_NO_MEM;
    return panel8266_start(&settings.panel, network_task);
}

void app_main(void)
{
    started_at_ms = monotonic_ms();
    esp_err_t err = pu8266_config_load(&settings);
    if (err == ESP_OK) {
        apply_log_settings();
        err = initialize_panel();
    }
    if (err == ESP_OK) {
        pu8266_log(PU8266_LOG_INFO, TAG, "Pepeunit environment loaded");
        err = start_wifi();
    }
    if (err == ESP_OK) run_network();
    pu8266_log(PU8266_LOG_CRITICAL, TAG, "Startup failed; check .env and hardware: %s",
               esp_err_to_name(err));
    pu8266_log_console();
}
