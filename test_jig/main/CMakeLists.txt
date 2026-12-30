set(JIG_SRCS
    "main.c"
    "jig_cfg.c"
    "jig_log.c"
    "jig_ota.c"
    "jig_sensor.c"
    "jig_motor.c"
    "jig_wifi.c"
    "jig_cmd.c"
    "jig_compass.c"
    "jig_test.c"
    "jig_web.c"
)

idf_component_register(SRCS ${JIG_SRCS}
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES driver esp_driver_uart esp_driver_gpio
                                     esp_wifi esp_netif esp_event esp_http_server
                                     esp_timer nvs_flash lwip esp_http_client app_update
                                     esp_app_format esp_system esp_hw_support log)
