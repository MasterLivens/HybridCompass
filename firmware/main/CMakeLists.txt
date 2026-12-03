# HybridCompass firmware — ESP32-S3 port of the hardware pin map.
# Pin numbers are LOCKED to the JLCPCB PCBA netlist (FIRMWARE_SPEC.md §2.2 and
# HARDWARE_CHANGES.md).  Breadboard -> PCBA migration requires zero code change.
idf_component_register(SRCS "app_main.c"
                            "hc_cfg.c"
                            "hc_bsp.c"
                            "hc_pps.c"
                            "hd_proto.c"
                            "gnss_rx.c"
                            "imu_mag.c"
                            "solver.c"
                            "nav_out.c"
                      INCLUDE_DIRS "."
                      PRIV_REQUIRES driver esp_driver_i2c esp_driver_uart
                                    esp_driver_gpio esp_driver_mcpwm
                                    esp_adc nvs_flash esp_timer
                                    esp_hw_support esp_common log)
