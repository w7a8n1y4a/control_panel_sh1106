idf_component_register(
    SRCS "app_main.c" "provision.c" "../common/sh1106.c"
         "../common/panel_encoder.c" "../common/panel_frame.c"
    INCLUDE_DIRS "." "../common"
    REQUIRES pepeunit_esp_idf_client esp_driver_gpio esp_driver_i2c esp_pm
             esp_timer app_update esp_partition nvs_flash
)
