idf_component_register(
    SRCS "app_main.c" "panel8266.c" "soft_i2c.c" "pu8266_log.c" "pu8266_config.c" "pu8266_http.c"
         "pu_documents.c" "pu_base64.c" "../../common/panel_frame.c"
         "../../common/panel_encoder.c" "../../common/sh1106.c"
    INCLUDE_DIRS "." "../../common"
    EMBED_TXTFILES tls_roots.pem
    REQUIRES esp8266 esp_common freertos nvs_flash app_update spi_flash lwip json mqtt esp_http_client esp-tls)
