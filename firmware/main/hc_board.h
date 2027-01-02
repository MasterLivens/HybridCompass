/**
 * hc_board.h — HybridCompass board support: GPIO map + SoC guards.
 *
 * Source of truth: FIRMWARE_SPEC.md §2.2 / HARDWARE_CHANGES.md §"GPIO 对照表".
 * These numbers are frozen for the JLCPCB PCBA; a breadboard build uses the
 * exact same map, so the firmware is binary-identical between the two.
 */
#pragma once

#include <stdbool.h>
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

/* ==========================================================================
 * 1) I2C 9-axis sensor bus  (400 kHz, 4.7 k external pullups to +3V3_SENS)
 * ========================================================================== */
#define PIN_I2C_SDA          4
#define PIN_I2C_SCL          5
#define PIN_MAG_INT          6   /* MMC5983MA data-ready, active high (optional) */
#define PIN_IMU_INT1         7   /* LSM6DS3/ISM330/BNO085 INT1      (optional)  */
/* Only the PCBA's J9.6 R&D header uses this (10k pull-up), to reset a plug-in
 * BNO085.  Bench 9-axis modules (ISM330DHCX + MMC5983MA) have no RESET pin, so
 * the default is -1 = pin unused and never driven. */
#define PIN_SENS_RST         CONFIG_HC_SENS_RST_GPIO

/* ==========================================================================
 * 2) GNSS receivers (TAU1201 / HD8040D), 115200 8N1
 *    *_TX = MCU transmit -> module RXD      *_RX = MCU receive <- module TXD
 * ========================================================================== */
#define PIN_GNSS1_TX         9   /* UART1 TX -> antenna #1 (stern / aft base) */
#define PIN_GNSS1_RX        10   /* UART1 RX <- antenna #1                    */
#define PIN_GNSS1_PPS       11   /* UART1 1PPS -> MCPWM capture channel       */

#define PIN_GNSS2_TX        12   /* UART2 TX -> antenna #2 (bow / heading)    */
#define PIN_GNSS2_RX        13   /* UART2 RX <- antenna #2                    */
#define PIN_GNSS2_PPS       14   /* UART2 1PPS -> MCPWM capture channel       */

/* Main LC29H(EA) module RESET_N (active low). Wired to GPIO15 on the 2026-12-31
 * bench board; the main module RESET_CTL drives the secondary RESET_N. */
#define PIN_GNSS_RST         CONFIG_HC_GNSS_RST_GPIO

/* ==========================================================================
 * 3) Isolated marine buses
 * ========================================================================== */
#define PIN_CAN_TX          42   /* TWAI TX -> ISO7721DR -> TJA1051T  (250 k) */
#define PIN_CAN_RX          41   /* TWAI RX <- ISO7721DR <- TJA1051T          */
#define PIN_NMEA_TX         40   /* NMEA0183 (RS-422) TX -> SP490EEN          */
#define PIN_NMEA_RX         39   /* NMEA0183 (RS-422) RX <- SP490EEN          */

/* ==========================================================================
 * 4) Power telemetry, status LEDs, BOOT key
 * ========================================================================== */
/* ERRATUM: the netlist says GPIO38 = "ADC1_CH7", but ESP32-S3 has no ADC on
 * GPIO38 (ADC1 = GPIO1..10, ADC2 = GPIO11..20; ADC2 is also unusable while
 * Wi-Fi runs).  ADC1_CH7 is actually GPIO8.  Details in firmware/README.md. */
#ifdef CONFIG_HC_ENABLE_VIN_ADC
#define PIN_VIN_ADC         CONFIG_HC_VIN_ADC_GPIO
#else
#define PIN_VIN_ADC         (-1)  /* VIN telemetry not built (bench stage) */
#endif
#define PIN_LED_RTK          1   /* blue, sinks via 1k, ACTIVE HIGH */
#define PIN_LED_HDG          2   /* amber, sinks via 1k, ACTIVE HIGH */
#define PIN_BOOT             0   /* SW2, 10k pull-up, pressed = low  */

/* ==========================================================================
 * 5) USB / strapping / PSRAM — never touch
 * ========================================================================== */
#define PIN_USB_DM          19
#define PIN_USB_DP          20
/* GPIO35/36/37 = Octal PSRAM (hard-wired inside the WROOM-1-N16R8 module). */
#define HC_GPIO_IS_RESERVED(g)  ((g) == 35 || (g) == 36 || (g) == 37)
#define HC_GPIO_IS_STRAPPING(g) ((g) == 0  || (g) == 3  || (g) == 45 || (g) == 46)

#define HC_PIN_VALID(g)  ((g) >= 0 && (g) <= 48 && !HC_GPIO_IS_RESERVED(g))
/* -1 means "feature not fitted on this build" (see HC_SENS_RST_GPIO). */
#define HC_PIN_OK(g)     ((g) < 0 || HC_PIN_VALID(g))

/* Compile-time guard: a typo that points any feature at the PSRAM pins makes
 * the build fail instead of silently bricking PSRAM at power-up. */
_Static_assert(HC_PIN_VALID(PIN_I2C_SDA) && HC_PIN_VALID(PIN_I2C_SCL) &&
               HC_PIN_OK(PIN_SENS_RST) && HC_PIN_OK(PIN_MAG_INT) && HC_PIN_OK(PIN_IMU_INT1) &&
               HC_PIN_VALID(PIN_GNSS1_TX) && HC_PIN_VALID(PIN_GNSS1_RX) &&
               HC_PIN_VALID(PIN_GNSS1_PPS) &&
               HC_PIN_VALID(PIN_GNSS2_TX) && HC_PIN_VALID(PIN_GNSS2_RX) &&
               HC_PIN_VALID(PIN_GNSS2_PPS) &&
               HC_PIN_VALID(PIN_CAN_TX) && HC_PIN_VALID(PIN_CAN_RX) &&
               HC_PIN_VALID(PIN_NMEA_TX) && HC_PIN_VALID(PIN_NMEA_RX) &&
               HC_PIN_OK(PIN_VIN_ADC) && HC_PIN_OK(PIN_GNSS_RST) &&
               HC_PIN_VALID(PIN_LED_RTK) && HC_PIN_VALID(PIN_LED_HDG),
               "GPIO map collides with the Octal-PSRAM pins (35/36/37)");

/* UART port assignment (ESP32-S3 has 3 UARTs).
 * UART0 is free because the console runs on the native USB-Serial/JTAG. */
#define HC_GNSS1_UART        1   /* uart_port_t UART_NUM_1 */
#define HC_GNSS2_UART        2   /* uart_port_t UART_NUM_2 */
#define HC_NMEA0183_UART     0   /* uart_port_t UART_NUM_0 */

/* Task placement (SPEC §5.1) */
#define HC_CORE_SOLVER       1   /* GNSS parsers, IMU loop, baseline solver, EKF */
#define HC_CORE_COMMS        0   /* NMEA2000, NMEA0183, Wi-Fi/Web (M5)          */

/* Safety timeouts (SPEC §5.2 rule 2 — "fail silent") */
#define HC_NAV_MAX_AGE_MS    500 /* attitude/IMU chain must be fresher than this */
#define HC_GNSS_MAX_AGE_MS   2000

#ifdef __cplusplus
extern "C" {
#endif

/* Runtime pin audit lives in hc_bsp.h (hc_bsp_pin_audit). */

#ifdef __cplusplus
}
#endif
