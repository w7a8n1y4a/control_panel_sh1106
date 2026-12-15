#pragma once

#include <stdbool.h>

#include "esp_err.h"

#define PANEL_NVS_PARTITION "pepe_cfg"
#define PANEL_NVS_NAMESPACE "pepeunit"
#define PANEL_ENV_KEY "dotenv"
#define PANEL_ENV_MAX_BYTES 16384u

typedef struct {
    bool allow_http;
    bool mqtt_tls;
} panel_boot_options_t;

esp_err_t panel_provision(panel_boot_options_t *options);
