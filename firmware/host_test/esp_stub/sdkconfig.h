/*
 * Minimal sdkconfig.h for host-side compilation only (host_test/).
 * Mirrors the Kconfig surface in main/Kconfig.projbuild; keep it in sync when
 * adding options, otherwise the host tests and the gcc -fsyntax-only sweep will
 * not see the same macro surface as a real idf.py build.
 */
#pragma once

/* --- application options (mirror of main/Kconfig.projbuild) --- */
#define CONFIG_HC_BASELINE_MM 500
#define CONFIG_HC_BASELINE_ALIGN_STERN_AFT 1
#define CONFIG_HC_USE_MCPWM_CAPTURE 1
#define CONFIG_HC_PPS_WINDOW_MS 5000
#define CONFIG_HC_GNSS_RX_BUFSIZE 8192
#define CONFIG_HC_ENABLE_HD_STREAM 1
#define CONFIG_HC_LOG_SV_TABLE 0
#define CONFIG_HC_HDT_RATE_HZ 10
#define CONFIG_HC_NMEA0183_BAUD 38400
#define CONFIG_HC_N2K_SRC_ADDR 40
#define CONFIG_HC_ENABLE_N2K 1
#define CONFIG_HC_ENABLE_NMEA0183 1
#define CONFIG_HC_ENABLE_VIN_ADC 1
#define CONFIG_HC_VIN_ADC_GPIO 8
#define CONFIG_HC_VIN_DIVIDER_NUM 100
#define CONFIG_HC_VIN_DIVIDER_DEN 10
#define CONFIG_HC_SENS_RST_GPIO 15
#define CONFIG_HC_USE_SENSOR_INT_PINS 1
#define CONFIG_HC_I2C_KHZ 400
#define CONFIG_HC_MAG_DECLINATION_TENTHS 0
#define CONFIG_HC_HEADING_OFFSET_TENTHS 0
#define CONFIG_HC_MAG_YAW_TENTHS 0
#define CONFIG_HC_MOUNT_ROLL_TENTHS 0
#define CONFIG_HC_MOUNT_PITCH_TENTHS 0
#define CONFIG_HC_BOOT_LOG_DELAY_MS 0
#define CONFIG_HC_ENABLE_WIFI 0

/* --- SoC / toolchain bits the firmware touches --- */
#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 240
