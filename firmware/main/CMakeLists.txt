# HybridCompass firmware — ESP32-S3 port of the hardware pin map.
# Pin numbers are LOCKED to the JLCPCB netlist (FIRMWARE_SPEC.md §2.2 and
# HARDWARE_CHANGES.md).  Breadboard -> PCBA migration requires zero code change.
set(HC_SRCS
    "app_main.c"
    "hc_cfg.c"
    "hc_bsp.c"
    "hc_pps.c"
    "hd_proto.c"
    "hc_capture.c" # Codex 2026-12-05: raw UART recording
    "imu_mag.c"
    "solver.c"
    "nav_out.c"
    # Configuration / debug protocol layer (PROTOCOL.md).
    # The interpreter and the sentence builders are pure C:
    # host_test/ compiles them natively, no sockets here.
    "hc_cmd.c"
    "hc_tlm.c"
    "hc_log.c"
    "hc_ota.c"
    # Network carriers. hc_udp/hc_web need only lwIP, which is
    # always configured in; the Wi-Fi driver stays optional.
    "hc_wifi.c"
    "hc_udp.c"
    "hc_web.c"
)

# Isolated GNSS backend selection (Kconfig: HC_GNSS_BACKEND):
#  - CONFIG_HC_GNSS_BACKEND_LC29HEA    -> Quectel LC29H(EA) NMEA/PQTM driver
#  - CONFIG_HC_GNSS_BACKEND_RAW_SOLVER -> Dual TAU1201/HD8040D raw carrier-phase
if(CONFIG_HC_GNSS_BACKEND_LC29HEA)
    list(APPEND HC_SRCS "lc29h_proto.c" "lc29h_rx.c")
else()
    list(APPEND HC_SRCS "gnss_rx.c" "hc_timebase.c")
endif()

idf_component_register(SRCS ${HC_SRCS}
                      INCLUDE_DIRS "."
                      PRIV_REQUIRES driver esp_driver_i2c esp_driver_uart
                                    esp_driver_gpio esp_driver_mcpwm
                                    esp_adc nvs_flash esp_timer
                                    esp_hw_support esp_common log
                                    esp_netif lwip esp_http_server esp_wifi mdns
                                    app_update esp_app_format)

# Wi-Fi is deliberately off by default (SPEC §1.4: the 500 mA bench budget, and an
# extra 2.4 GHz transmitter next to a GNSS LNA is a variable we do not want during
# RTK bring-up). esp_wifi is listed above regardless: hc_wifi.c references it only
# when CONFIG_HC_ENABLE_WIFI=y, and with -ffunction-sections the linker discards the
# rest, so a Wi-Fi-less build pays no flash.
