COMPONENT_SRCDIRS := . ../../common
COMPONENT_ADD_INCLUDEDIRS := . ../../common
COMPONENT_REQUIRES := esp8266 esp_common freertos nvs_flash app_update spi_flash lwip json mqtt esp_http_client esp-tls
COMPONENT_EMBED_TXTFILES := tls_roots.pem
