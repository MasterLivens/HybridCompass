/**
 * imu_mag.c — I2C bus + LSM6DS3TR-C / ISM330DHCX + MMC5983MA drivers.
 *
 * !! REGISTER MAP NOTE (M1 bring-up task) -----------------------------------
 * The ST 6-DOF map below is straight from the ST datasheets (WHO_AM_I 0x6A /
 * 0x6B) and is safe.  The MMC5983MA control-register offsets follow the QST
 * datasheet; they are the only values in this file that must be eyeballed once
 * against the datasheet of the exact die you received (QST ships MMC5983MA and
 * MMC5603MJ with near-identical maps but different default sensitivities).
 * hc_mag_reg_dump() prints 0x00..0x1F so this check takes seconds:
 *   after hc_mag_set_reset() the raw counts must jump then settle.
 * ---------------------------------------------------------------------------
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "imu_mag.h"
#include "hc_board.h"

static const char *TAG = "sens";

/* ------------------------------------------------------------- I2C bus setup */
#define HC_I2C_PORT      I2C_NUM_0
#define HC_I2C_HZ        (CONFIG_HC_I2C_KHZ * 1000)
#define HC_I2C_TIMEOUT   100          /* ms per transaction */

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_imu_dev;
static i2c_master_dev_handle_t s_mag_dev;
static hc_sensor_stat_t        s_stat;

esp_err_t hc_i2c_bus_init(void)
{
    if (PIN_SENS_RST >= 0) {
        /* PCBA J9.6 only: pull a plug-in module out of reset before probing.
         * LSM6DS3TR-C/MMC5983MA pull RESET down internally, so an undriven RESET
         * on that header leaves them in reset forever. */
        gpio_reset_pin((gpio_num_t)PIN_SENS_RST);
        gpio_set_direction((gpio_num_t)PIN_SENS_RST, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)PIN_SENS_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level((gpio_num_t)PIN_SENS_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
    } else {
        ESP_LOGI(TAG, "sensor RESET pin unused (HC_SENS_RST_GPIO=-1): the 9-axis module "
                      "has no RST, parts come up on their internal power-on reset");
    }

    /* Pre-flight, before the pads move to the I2C controller: a bus that cannot
     * go high means the sensor rail is off, SDA/SCL are swapped, or a sensor is
     * held in reset - no address scan will ever ACK in that state. */
    gpio_config_t pc = {
        .pin_bit_mask = (1ULL << PIN_I2C_SDA) | (1ULL << PIN_I2C_SCL),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&pc);
    vTaskDelay(pdMS_TO_TICKS(5));
    const int sda = gpio_get_level(PIN_I2C_SDA);
    const int scl = gpio_get_level(PIN_I2C_SCL);
    ESP_LOGI(TAG, "I2C idle levels: SDA(GPIO%d)=%d  SCL(GPIO%d)=%d  (both must be 1, bus @%d kHz)",
             PIN_I2C_SDA, sda, PIN_I2C_SCL, scl, CONFIG_HC_I2C_KHZ);
    if (!sda || !scl) {
        ESP_LOGE(TAG, "I2C is held LOW: sensor rail off / SDA-SCL swapped / sensor stuck in "
                      "reset / module not seated");
    }

    i2c_master_bus_config_t bc = {
        .i2c_port = HC_I2C_PORT,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,   /* 4.7k external present (R18/R19) */
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bc, &s_bus), TAG, "bus init");
    return ESP_OK;
}

/* Bus recovery: a slave that loses power or is reset mid-transaction keeps SDA
 * asserted low forever, and no address will ever ACK again until the master
 * clocks nine pulses plus a STOP.  IDF's driver does that for us. */

static void i2c_bus_recover(void)
{
    const int sda = gpio_get_level(PIN_I2C_SDA);
    const int scl = gpio_get_level(PIN_I2C_SCL);
    ESP_LOGW(TAG, "bus levels SDA=%d SCL=%d: trying 9-clock recovery + STOP", sda, scl);
    const esp_err_t e = i2c_master_bus_reset(s_bus);
    vTaskDelay(pdMS_TO_TICKS(5));
    const int sda2 = gpio_get_level(PIN_I2C_SDA);
    const int scl2 = gpio_get_level(PIN_I2C_SCL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_reset failed: %s", esp_err_to_name(e));
    }
    if (!sda2 || !scl2) {
        ESP_LOGE(TAG, "bus still stuck (SDA=%d SCL=%d): the module is unpowered, its GND "
                      "is not bonded, or SDA/SCL are shorted/swapped - no scan can succeed",
                 sda2, scl2);
    } else {
        ESP_LOGI(TAG, "bus recovered (SDA=%d SCL=%d)", sda2, scl2);
    }
}

static int i2c_scan_once(int *ghost_out)
{
    int found = 0;
    *ghost_out = 0;
    for (uint8_t a = 0x08; a <= 0x77; a++) {
        if (i2c_master_probe(s_bus, a, HC_I2C_TIMEOUT) != ESP_OK) {
            continue;
        }
        if (i2c_master_probe(s_bus, a, HC_I2C_TIMEOUT) != ESP_OK) {
            ESP_LOGD(TAG, "unstable ACK at 0x%02X (ignored)", a);
            (*ghost_out)++;
            continue;
        }
        ESP_LOGI(TAG, "I2C device ACK at 0x%02X", a);
        found++;
    }
    return found;
}

int hc_i2c_scan(void)
{
    /* Two consecutive ACKs required.  With bench jumpers at 400 kHz a marginal
     * SDA edge is read as a low ACK bit and the scan invents addresses such as
     * 0x12/0x4E; a real device ACKs every time. */
    int ghost = 0;
    int found = i2c_scan_once(&ghost);
    if (found == 0) {
        /* Nothing answered: the bus may be held low by a slave that lost power
         * mid-transaction.  Clock it free and try once more. */
        i2c_bus_recover();
        found = i2c_scan_once(&ghost);
    }
    if (found == 0) {
        ESP_LOGE(TAG, "I2C bus empty (%d unstable ACK%s) - check the module's VDD/GND, "
                      "SDA/SCL swap (SPEC 2.3 #3) and connector seating; on long jumper "
                      "wires also try HC_I2C_KHZ=100",
                 ghost, ghost == 1 ? "" : "s");
    } else if (ghost) {
        ESP_LOGW(TAG, "%d unstable ACK%s suppressed - the bus edges are marginal", ghost,
                 ghost == 1 ? "" : "s");
    }
    return found;
}

/* ------------------------------------------------------------ ST 6-DOF IMU */
#define LSM_REG_CTRL1_XL   0x10
#define LSM_REG_CTRL2_G    0x11
#define LSM_REG_CTRL3_C    0x12
#define LSM_REG_CTRL6_C    0x15   /* ISM330DHCX: X-FIFO write-to-master */
#define LSM_REG_CTRL7_G    0x16   /* ISM330DHCX: full gyroscope range   */
#define LSM_REG_STATUS     0x1E
#define LSM_REG_WHO_AM_I   0x0F
#define LSM_REG_OUTX_L_G   0x22   /* gyro  X L .. accel H (0x2D) */
#define LSM_REG_OUTX_L_XL  0x28

#define LSM6DS3_WHOAMI     0x6A
#define ISM330_WHOAMI      0x6B

/* 104 Hz ODR | FS_XL = +/-4 g.  FS_XL[1:0] encoding is 00:+/-2g, 01:+/-16g,
 * 10:+/-4g, 11:+/-8g on both LSM6DS3TR-C and ISM330DHCX: 0x44 selected
 * +/-16 g while LSM_ACC_LSB assumed 4 g (readings 4x too small). 0x48 = 10. */
#define LSM_CTRL1_XL_VAL   0x48
/* 104 Hz ODR | FS_G  = +/-500 dps */
#define LSM_CTRL2_G_VAL    0x44
/* BDU (bit6) + IF_INC (bit2); deliberately no SWRESET bit. 0x14 was PP_OD +
 * IF_INC (BDU off), letting a 12-byte burst read tear across an ODR update. */
#define LSM_CTRL3_C_VAL    0x44

/* LSB -> SI, for the ranges selected above */
#define LSM_ACC_LSB         (4.0f * 9.80665f / 32768.0f)   /* m/s^2 per LSB */
#define LSM_GYRO_LSB        (500.0f * 0.01745329252f / 32768.0f) /* rad/s   */

static esp_err_t reg_write(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    const uint8_t d[2] = { reg, val };
    return i2c_master_transmit(dev, d, 2, HC_I2C_TIMEOUT);
}

static esp_err_t reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(dev, &reg, 1, out, n, HC_I2C_TIMEOUT);
}

static int16_t le16_to_i16(const uint8_t *lo_first)
{
    /* ST parts are little-endian: LSB first */
    return (int16_t)(((uint16_t)lo_first[1] << 8) | lo_first[0]);
}

static esp_err_t imu_attach(uint8_t addr)
{
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = HC_I2C_HZ,
    };
    return i2c_master_bus_add_device(s_bus, &dc, &s_imu_dev);
}

/* ----------------------------------------------------------- MMC5983MA mag */
/* QST/MEMSIC MMC5983MA Rev-A register map, cross-checked against SparkFun's
 * reference driver for the 9DoF ISM330DHCX+MMC5983MA module (the board the bench
 * build uses).  Datasheet names: "Internal control 0/1/2/3".
 *
 *   0x00 X_OUT_0 = X[17:10]   0x01 X_OUT_1 = X[9:2]
 *   0x02 Y_OUT_0 = Y[17:10]   0x03 Y_OUT_1 = Y[9:2]
 *   0x04 Z_OUT_0 = Z[17:10]   0x05 Z_OUT_1 = Z[9:2]
 *   0x06 XYZ_OUT_2 = X[1:0]<<6 | Y[1:0]<<4 | Z[1:0]<<2   (18-bit outputs!)
 *   0x07 T_OUT  temperature, unsigned, -75...125 C, 0.8 C/LSB (0 = -75 C)
 *   0x08 STATUS (bit0 Meas_M_Done, bit1 Meas_T_Done, bit4 OTP_Read_Done)
 *   0x09 CTR0: bit0 TM_M, bit1 TM_T, bit2 INT_MEAS_DONE_EN,
 *              bit3 SET, bit4 RESET, bit5 AUTO_SR_EN, bit6 OTP_READ
 *   0x0A CTR1: bit7 SW_RST, bit4 YZ_INHIBIT, bit2 X_INHIBIT, bits1:0 BW
 *              BW=00 50 Hz/0.4 mG rms, BW=01 100 Hz/0.6 mG, BW=10 225 Hz/0.8 mG,
 *              BW=11 580 Hz/1.2 mG
 *   0x0B CTR2: bit7 EN_PRD_SET, bits6:4 PRD_SET, bit3 CMM_EN, bits2:0 CM_FREQ
 *              CM_FREQ: 100=50 Hz, 101=100 Hz, 110=200 Hz(BW=01), 111=1000 Hz(BW=11)
 *              PRD_SET = SET every N measurements: 001=25, 010=75, 011=100, 100=250...
 *              (periodic SET requires BOTH EN_PRD_SET and AUTO_SR_EN and CMM_EN)
 *   0x0C CTR3: self-test / SPI 3-wire
 *   0x2F PRODUCT_ID = 0x30
 *
 * Full scale +/-8 G; 18-bit mode sensitivity is 16384 counts/G, i.e. an LSB of
 * 0.0610 uT (datasheet quotes 0.0625 mG/LSB).  Null-field output = 131072 counts.
 * CTR0/CTR2 do not read back reliably, so CTR0 is shadowed and written whole. */
#define MMC_ADDR           0x30
#define MMC_REG_XOUT       0x00   /* burst 8: X,Y,Z[17:2] + low bits + T_OUT */
#define MMC_REG_TOUT       0x07
#define MMC_REG_STATUS     0x08
#define MMC_REG_CTR0       0x09   /* SET / RESET / AUTO_SR_EN live here */
#define MMC_REG_CTR1       0x0A   /* SW_RST, channel inhibit, filter BW */
#define MMC_REG_CTR2       0x0B   /* continuous mode rate + periodic SET */
#define MMC_REG_CTR3       0x0C
#define MMC_REG_PROD_ID    0x2F
#define MMC_PROD_ID        0x30

#define MMC_CTR0_AUTO_SR   0x20   /* automatic SET/RESET around measurements */
#define MMC_CTR0_TM_M      0x01   /* trigger one magnetic measurement (self-clearing) */
#define MMC_STATUS_M_RDY   0x20   /* M_DATA_READY */
#define MMC_CTR0_TM_T      0x02   /* temperature measurement enable (T_OUT) */
#define MMC_CTR0_SET       0x08
#define MMC_CTR0_RESET     0x10
#define MMC_CTR1_SW_RST    0x80
#define MMC_CTR1_BW_100HZ  0x01   /* BW=01: 100 Hz bandwidth, 0.6 mG rms noise */
#define MMC_CTR2_EN_PRD    0x80   /* periodic SET every PRD_SET measurements */
#define MMC_CTR2_PRD_100   0x30   /* PRD_SET=011 -> every 100 meas = 1 s @100 Hz */
#define MMC_CTR2_CMM_EN    0x08   /* continuous measurement mode */
#define MMC_CTR2_CM_100HZ  0x05   /* CM_FREQ[2:0] = 101 -> 100 Hz */

/* Field outputs are 18-bit UNSIGNED with the zero field at 2^17 = 131072. */
#define MMC_MID            131072.0f
/* Datasheet Rev A, first page: 0.0625 mG per LSB in 18-bit operation mode, and
 * 1 mG = 0.1 uT, so one count = 0.00625 uT.  2^17 counts = 819 uT, which is the
 * +/-8 Gauss full scale the same sentence quotes.  The SparkFun examples divide by
 * 2^17 and call the result "-1..1", which implies 0.006104 uT/count - 2.4% low;
 * that difference is inside the part's own sensitivity tolerance but there is no
 * reason to carry it, so use the datasheet number. */
#ifndef MMC_LSB_UT
#define MMC_LSB_UT         (0.0625f * 0.1f)      /* uT per 18-bit count */
#endif
#ifndef MMC_TEMP_LSB_C
#define MMC_TEMP_LSB_C     0.8f                  /* T = -75 C + 0.8 C * T_OUT */
#endif
#ifndef MMC_TEMP_OFF_C
#define MMC_TEMP_OFF_C     (-75.0f)
#endif

static uint8_t s_mag_ctr0;        /* shadow: CTR0 is not readable back */

/* SET/RESET differential state (see hc_mag_set_reset). Counts are uT. */
static float s_bridge_off[3];     /* sensor's own zero-field error, subtracted */
static float s_bdiff[3];          /* the field itself, for the log */
static bool  s_bridge_valid;

static esp_err_t mag_attach(uint8_t addr)
{
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = HC_I2C_HZ,
    };
    return i2c_master_bus_add_device(s_bus, &dc, &s_mag_dev);
}

/** PROD_ID check + continuous 100 Hz + automatic SET/RESET (SPEC §4). */
static esp_err_t mag_configure(void)
{
    uint8_t id = 0;
    ESP_RETURN_ON_ERROR(reg_read(s_mag_dev, MMC_REG_PROD_ID, &id, 1), TAG, "mag PROD_ID");
    if (id != MMC_PROD_ID) {
        ESP_LOGE(TAG, "0x30 answered but PRODUCT_ID = 0x%02X (expected 0x30) - "
                      "not an MMC5983MA?", id);
        return ESP_ERR_NOT_FOUND;
    }

    reg_write(s_mag_dev, MMC_REG_CTR1, MMC_CTR1_SW_RST);   /* soft reset */
    vTaskDelay(pdMS_TO_TICKS(30));                         /* datasheet: 10 ms power-on */
    reg_write(s_mag_dev, MMC_REG_CTR1, MMC_CTR1_BW_100HZ); /* 100 Hz bandwidth */

    /* AUTO_SR_EN is mandatory for the hardware periodic SET below; TM_T makes the
     * part also return its die temperature in T_OUT (used for drift watch). */
    s_mag_ctr0 = MMC_CTR0_AUTO_SR | MMC_CTR0_TM_T;
    ESP_RETURN_ON_ERROR(reg_write(s_mag_dev, MMC_REG_CTR0, s_mag_ctr0), TAG, "CTR0");

    reg_write(s_mag_dev, MMC_REG_CTR3, 0x00);              /* channels on, no self-test */
    /* Continuous 100 Hz + the part's own periodic SET every 100 measurements: that
     * removes thermally induced null-field drift without the MCU having to pulse
     * SET/RESET, and it cannot be missed while the MCU is busy. */
    ESP_RETURN_ON_ERROR(reg_write(s_mag_dev, MMC_REG_CTR2,
                                  MMC_CTR2_CMM_EN | MMC_CTR2_CM_100HZ |
                                  MMC_CTR2_EN_PRD | MMC_CTR2_PRD_100), TAG, "CTR2");
    vTaskDelay(pdMS_TO_TICKS(20));                         /* first sample */
    return ESP_OK;
}

/** A pair of readings taken in continuous mode, 25 ms apart.
 *  Continuous mode is left running: at 100 Hz the next sample arrives inside the
 *  25 ms window, and re-using the read path that is known to work avoids the
 *  single-shot trigger, which on this part does not set M_DATA_READY the way the
 *  datasheet implies it should. */
static esp_err_t mag_sample_cont(int32_t out[3])
{
    uint8_t b[8];
    ESP_RETURN_ON_ERROR(reg_read(s_mag_dev, MMC_REG_XOUT, b, sizeof b), TAG, "M burst");
    out[0] = ((int32_t)(((uint32_t)b[0] << 8) | b[1]) << 2) + (b[6] >> 6) - (int32_t)MMC_MID;
    out[1] = ((int32_t)(((uint32_t)b[2] << 8) | b[3]) << 2) + ((b[6] >> 4) & 3u) - (int32_t)MMC_MID;
    out[2] = ((int32_t)(((uint32_t)b[4] << 8) | b[5]) << 2) + ((b[6] >> 2) & 3u) - (int32_t)MMC_MID;
    s_stat.mag_temp_c = MMC_TEMP_OFF_C + MMC_TEMP_LSB_C * (float)b[7];
    return ESP_OK;
}

esp_err_t hc_mag_set_reset(void)
{
    if (!s_mag_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Take the field twice: once with the AMR bridge pulsed one way (SET) and once
     * the other (RESET). A magnetic field reverses between the two; the bridge's
     * own zero-field offset does not. So
     *     field  = (M_set - M_reset)/2      offset = (M_set + M_reset)/2
     * separates the part's inherent error (datasheet: tens of uT, and the reason
     * an uncalibrated |B| of 154 uT looked plausible) from a field that is really
     * sitting next to the board (nickel-plated headers, a shield can, a magnetised
     * screw). Only the first term is removed by subtracting the offset below; the
     * second is real and no amount of software should remove it.
     *
     * The chip's own AUTO_SR_EN is dropped for the duration: with it enabled the
     * part applies its own SET/RESET around every conversion, so "a sample taken
     * after SET" and "a sample taken after RESET" are not what they say they are
     * and the split below measures nothing. Continuous conversion keeps running so
     * the samples come from the same read path that produced the reading in the
     * first place. */
    reg_write(s_mag_dev, MMC_REG_CTR0, (uint8_t)(s_mag_ctr0 & ~MMC_CTR0_AUTO_SR));
    vTaskDelay(pdMS_TO_TICKS(6));

    int32_t m_set[3], m_rst[3];
    esp_err_t e = ESP_OK;
    e |= reg_write(s_mag_dev, MMC_REG_CTR0,
                   (uint8_t)((s_mag_ctr0 & ~MMC_CTR0_AUTO_SR) | MMC_CTR0_SET));
    vTaskDelay(pdMS_TO_TICKS(25));
    e |= mag_sample_cont(m_set);
    e |= reg_write(s_mag_dev, MMC_REG_CTR0,
                   (uint8_t)((s_mag_ctr0 & ~MMC_CTR0_AUTO_SR) | MMC_CTR0_RESET));
    vTaskDelay(pdMS_TO_TICKS(25));
    e |= mag_sample_cont(m_rst);
    /* Leave the part polarised in the SET state. After a RESET pulse the response
     * is inverted until the next SET, and with the periodic SET suspended that
     * inverted state is what the 100 Hz task would then read: a heading computed
     * from it is 180 degrees wrong, silently. */
    e |= reg_write(s_mag_dev, MMC_REG_CTR0,
                   (uint8_t)((s_mag_ctr0 & ~MMC_CTR0_AUTO_SR) | MMC_CTR0_SET));
    vTaskDelay(pdMS_TO_TICKS(25));
    e |= reg_write(s_mag_dev, MMC_REG_CTR0, s_mag_ctr0);   /* AUTO_SR back on */
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "SET/RESET pair failed: %s", esp_err_to_name(e));
        return ESP_FAIL;
    }

    for (int i = 0; i < 3; i++) {
        s_bdiff[i] = 0.5f * (float)(m_set[i] - m_rst[i]) * MMC_LSB_UT;
        s_bridge_off[i] = 0.5f * (float)(m_set[i] + m_rst[i]) * MMC_LSB_UT;
    }
    s_bridge_valid = true;
    s_stat.bridge_valid = true;
    for (int i = 0; i < 3; i++) {
        s_stat.bdiff_uT[i] = s_bdiff[i];
        s_stat.bridge_off_uT[i] = s_bridge_off[i];
    }
    const float mb = sqrtf(s_bdiff[0] * s_bdiff[0] + s_bdiff[1] * s_bdiff[1] +
                           s_bdiff[2] * s_bdiff[2]);
    const float mo = sqrtf(s_bridge_off[0] * s_bridge_off[0] +
                           s_bridge_off[1] * s_bridge_off[1] +
                           s_bridge_off[2] * s_bridge_off[2]);
    ESP_LOGI(TAG, "SET/RESET pair: field %+.1f/%+.1f/%+.1f uT (|B|=%.1f),"
                  " bridge offset %+.1f/%+.1f/%+.1f uT (|O|=%.1f)",
             (double)s_bdiff[0], (double)s_bdiff[1], (double)s_bdiff[2], (double)mb,
             (double)s_bridge_off[0], (double)s_bridge_off[1], (double)s_bridge_off[2],
             (double)mo);
    if (mo > 0.5f * mb) {
        ESP_LOGW(TAG, "most of the measured field is the sensor's own bridge offset"
                      " (|O|=%.1f uT) - subtracted from every reading from now on", (double)mo);
    } else {
        ESP_LOGI(TAG, "bridge offset is small: |B|=%.1f uT is a REAL field near the"
                      " board (earth field here is ~45 uT) - look for a magnet, a"
                      " plated header, a shield can or a steel screw, not for a scaling bug",
                 (double)mb);
    }
    s_stat.n_setreset++;
    return ESP_OK;
}

void hc_mag_reg_dump(void)
{
    if (!s_mag_dev) {
        ESP_LOGW(TAG, "no magnetometer attached");
        return;
    }
    uint8_t buf[13];
    const esp_err_t e = reg_read(s_mag_dev, 0x00, buf, sizeof buf);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "mag burst read failed: %s", esp_err_to_name(e));
        return;
    }
    ESP_LOGI(TAG, "MMC 0x00..0x0C (X,Y,Z out + low bits, T_OUT, STATUS, CTR0..CTR3):");
    ESP_LOGI(TAG, "  %02X %02X %02X %02X %02X %02X %02X %02X   "
                  "%02X %02X %02X %02X %02X",
             buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6], buf[7],
             buf[8], buf[9], buf[10], buf[11], buf[12]);
    uint8_t id = 0;
    if (reg_read(s_mag_dev, MMC_REG_PROD_ID, &id, 1) == ESP_OK) {
        ESP_LOGI(TAG, "  PRODUCT_ID(0x2F) = 0x%02X (expect 0x30)", id);
    }
}

/* ------------------------------------------------------------- probe & init */
/* SENS_RST handling modes tried during bring-up discovery: this net is a
 * reset (active low) on the BNO085 add-on and may be unpopulated on the bare
 * PCBA, so the probe sequence tries driven-high, a real pulse, and floating. */
static void sens_rst_apply(int mode)
{
    if (PIN_SENS_RST < 0) {
        return;      /* module has no RESET - nothing to drive */
    }
    switch (mode) {
    case 0:                                    /* hold out of reset */
        gpio_reset_pin((gpio_num_t)PIN_SENS_RST);
        gpio_set_direction((gpio_num_t)PIN_SENS_RST, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)PIN_SENS_RST, 1);
        break;
    case 1:                                    /* explicit reset pulse */
        gpio_set_direction((gpio_num_t)PIN_SENS_RST, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)PIN_SENS_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level((gpio_num_t)PIN_SENS_RST, 1);
        break;
    default:                                   /* leave the pin alone */
        gpio_reset_pin((gpio_num_t)PIN_SENS_RST);
        break;
    }
    vTaskDelay(pdMS_TO_TICKS(60));   /* MMC5983MA needs up to 50 ms for OTP load */
}

/* Release one device handle and clear only that device's status, so a periodic
 * recovery of the missing/failed half never disturbs the working peer. */
static void imu_detach(void)
{
    if (s_imu_dev) {
        (void)i2c_master_bus_rm_device(s_imu_dev);
        s_imu_dev = NULL;
    }
    s_stat.kind = HC_IMU_NONE;
    s_stat.imu_addr = 0;
    s_stat.whoami_txt[0] = '\0';
}

static void mag_detach(void)
{
    if (s_mag_dev) {
        (void)i2c_master_bus_rm_device(s_mag_dev);
        s_mag_dev = NULL;
    }
    s_stat.mag_present = false;
    s_stat.mag_addr = 0;
    s_stat.bridge_valid = false;
    memset(s_stat.bridge_off_uT, 0, sizeof s_stat.bridge_off_uT);
    memset(s_stat.bdiff_uT, 0, sizeof s_stat.bdiff_uT);
    s_bridge_valid = false;
    memset(s_bridge_off, 0, sizeof s_bridge_off);
    memset(s_bdiff, 0, sizeof s_bdiff);
}

/* Probe + configure just the IMU. On failure s_stat.kind is HC_IMU_NONE and the
 * old handle has been released, so the caller may retry safely. */
static esp_err_t imu_probe_and_configure(void)
{
    imu_detach();
    static const uint8_t imu_addrs[] = { 0x6A, 0x6B };
    for (size_t i = 0; i < sizeof imu_addrs; i++) {
        const uint8_t a = imu_addrs[i];
        if (i2c_master_probe(s_bus, a, HC_I2C_TIMEOUT) != ESP_OK) {
            continue;
        }
        uint8_t who = 0;
        if (imu_attach(a) != ESP_OK) {
            imu_detach();
            continue;
        }
        if (reg_read(s_imu_dev, LSM_REG_WHO_AM_I, &who, 1) != ESP_OK) {
            imu_detach();
            continue;
        }
        if (who == LSM6DS3_WHOAMI) {
            s_stat.kind = HC_IMU_LSM6DS3;
        } else if (who == ISM330_WHOAMI) {
            s_stat.kind = HC_IMU_ISM330DHCX;
        } else {
            ESP_LOGW(TAG, "IMU at 0x%02X reports WHO_AM_I 0x%02X (ignored)", a, who);
            imu_detach();
            continue;
        }
        s_stat.imu_addr = a;
        snprintf(s_stat.whoami_txt, sizeof s_stat.whoami_txt,
                 "%s @0x%02X who=0x%02X",
                 (s_stat.kind == HC_IMU_LSM6DS3) ? "LSM6DS3TR-C" : "ISM330DHCX", a, who);

        reg_write(s_imu_dev, LSM_REG_CTRL3_C, 0x01);   /* SWRESET */
        vTaskDelay(pdMS_TO_TICKS(20));
        reg_write(s_imu_dev, LSM_REG_CTRL3_C, LSM_CTRL3_C_VAL);   /* BDU + IF_CFG_1 */
        if (s_stat.kind == HC_IMU_ISM330DHCX) {
            reg_write(s_imu_dev, LSM_REG_CTRL6_C, 0x01);  /* X-FIFO WTM=1 */
            reg_write(s_imu_dev, LSM_REG_CTRL7_G, 0x00);  /* full gyro FS */
        }
        reg_write(s_imu_dev, LSM_REG_CTRL1_XL, LSM_CTRL1_XL_VAL);
        reg_write(s_imu_dev, LSM_REG_CTRL2_G,  LSM_CTRL2_G_VAL);
        vTaskDelay(pdMS_TO_TICKS(20));
        return ESP_OK;
    }
    imu_detach();
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t mag_probe_and_configure(void)
{
    mag_detach();
    if (i2c_master_probe(s_bus, MMC_ADDR, HC_I2C_TIMEOUT) != ESP_OK ||
        mag_attach(MMC_ADDR) != ESP_OK) {
        mag_detach();
        return ESP_ERR_NOT_FOUND;
    }
    if (mag_configure() != ESP_OK) {
        ESP_LOGE(TAG, "magnetometer at 0x30 failed configuration - magnetic path disabled");
        mag_detach();
        return ESP_FAIL;
    }
    s_stat.mag_present = true;
    s_stat.mag_addr = MMC_ADDR;
    hc_mag_set_reset();                 /* degauss pulse at boot */
    float m0[3];
    if (hc_mag_read(m0) == ESP_OK) {
        ESP_LOGI(TAG, "mag first sample (uT, mid-scale removed): "
                      "X %+.1f  Y %+.1f  Z %+.1f  |B| %.1f",
                 (double)m0[0], (double)m0[1], (double)m0[2],
                 (double)sqrtf(m0[0] * m0[0] + m0[1] * m0[1] + m0[2] * m0[2]));
    }
    return ESP_OK;
}

esp_err_t hc_imu_reprobe(void)
{
    return imu_probe_and_configure();
}

esp_err_t hc_mag_reprobe(void)
{
    return mag_probe_and_configure();
}

esp_err_t hc_sensors_init(hc_sensor_stat_t *stat_out)
{
    /* Release any handles left from a previous full init (REINIT SENS). */
    imu_detach();
    mag_detach();
    memset(&s_stat, 0, sizeof s_stat);
    s_bridge_valid = false;

    /* Retry discovery: a bench module on jumper wires can seat poorly, and a
     * single failed scan would otherwise disable the whole magnetic fallback for
     * the rest of the run (hc_sensors_init() is also re-called every 5 s by the
     * sensor task until it succeeds). */
    static const int rst_seq[4] = { 0, 1, 2, 0 };
    int found = 0;
    for (int attempt = 0; attempt < 4; attempt++) {
        sens_rst_apply(rst_seq[attempt]);
        found = hc_i2c_scan();
        if (found > 0) {
            if (attempt) {
                ESP_LOGW(TAG, "9-axis answered on probe attempt %d", attempt + 1);
            }
            break;
        }
    }
    if (found == 0) {
        ESP_LOGE(TAG, "no I2C device in 4 attempts (bus idles high): module VDD/GND, "
                      "SDA/SCL, seating%s",
                 PIN_SENS_RST >= 0 ? ", and SENS_RST (must be high or tied to 3V3)" : "");
    }

    /* Interrupt pins are inputs; the firmware polls at 100 Hz instead, but they
     * are only configured when the module actually brings them out. */
#if CONFIG_HC_USE_SENSOR_INT_PINS
    gpio_reset_pin((gpio_num_t)PIN_MAG_INT);
    gpio_set_direction((gpio_num_t)PIN_MAG_INT, GPIO_MODE_INPUT);
    gpio_reset_pin((gpio_num_t)PIN_IMU_INT1);
    gpio_set_direction((gpio_num_t)PIN_IMU_INT1, GPIO_MODE_INPUT);
#endif

    (void)imu_probe_and_configure();
    (void)mag_probe_and_configure();

    /* --- BNO085 fallback (J9) -------------------------------------------- */
    for (uint8_t a = 0x4A; a <= 0x4B; a++) {
        if (i2c_master_probe(s_bus, a, HC_I2C_TIMEOUT) == ESP_OK) {
            s_stat.bno085_present = true;
            ESP_LOGW(TAG, "BNO085 detected at 0x%02X — SHTP/SH-2 driver is an M4 "
                          "task; using it instead of the native 9-axis chain "
                          "requires the M4 milestone work", a);
            break;
        }
    }

    if (stat_out) {
        *stat_out = s_stat;
    }

    if (s_stat.kind == HC_IMU_NONE && !s_stat.mag_present) {
        ESP_LOGE(TAG, "no 9-axis sensor found — heading output stays DISABLED");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "IMU: %s | MAG: %s | BNO085: %s",
             s_stat.kind ? s_stat.whoami_txt : "none",
             s_stat.mag_present ? "MMC5983MA" : "none",
             s_stat.bno085_present ? "present" : "no");
    return ESP_OK;
}

const hc_sensor_stat_t *hc_sensors_status(void)
{
    return &s_stat;
}

/* -------------------------------------------------------------------- reads */
esp_err_t hc_imu_read(float acc[3], float gyro[3])
{
    if (!s_imu_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[12];
    const esp_err_t e = reg_read(s_imu_dev, LSM_REG_OUTX_L_G, b, sizeof b);
    if (e != ESP_OK) {
        s_stat.n_imu_read_err++;
        return e;
    }
    if (gyro) {
        gyro[0] = le16_to_i16(&b[0]) * LSM_GYRO_LSB;
        gyro[1] = le16_to_i16(&b[2]) * LSM_GYRO_LSB;
        gyro[2] = le16_to_i16(&b[4]) * LSM_GYRO_LSB;
    }
    if (acc) {
        acc[0] = le16_to_i16(&b[6]) * LSM_ACC_LSB;
        acc[1] = le16_to_i16(&b[8]) * LSM_ACC_LSB;
        acc[2] = le16_to_i16(&b[10]) * LSM_ACC_LSB;
    }
    if (!isfinite(acc[0]) || !isfinite(gyro[2])) {   /* SPEC §5.2 #2 */
        s_stat.n_imu_read_err++;
        return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}

esp_err_t hc_mag_read(float mag[3])
{
    if (!s_mag_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[8];                                  /* X,Y,Z out + low bits + T_OUT */
    const esp_err_t e = reg_read(s_mag_dev, MMC_REG_XOUT, b, sizeof b);
    if (e != ESP_OK) {
        s_stat.n_mag_read_err++;
        return e;
    }
    /* 18-bit unsigned, zero field at 2^17 (datasheet / reference driver). */
    const int32_t x = ((int32_t)(((uint32_t)b[0] << 8) | b[1]) << 2) + (b[6] >> 6) - (int32_t)MMC_MID;
    const int32_t y = ((int32_t)(((uint32_t)b[2] << 8) | b[3]) << 2) + ((b[6] >> 4) & 3u) - (int32_t)MMC_MID;
    const int32_t z = ((int32_t)(((uint32_t)b[4] << 8) | b[5]) << 2) + ((b[6] >> 2) & 3u) - (int32_t)MMC_MID;
    if (mag) {
        const float sc = (MMC_LSB_UT > 0.0f) ? MMC_LSB_UT : 1.0f;   /* counts or uT */
        mag[0] = (float)x * sc - (s_bridge_valid ? s_bridge_off[0] : 0.0f);
        mag[1] = (float)y * sc - (s_bridge_valid ? s_bridge_off[1] : 0.0f);
        mag[2] = (float)z * sc - (s_bridge_valid ? s_bridge_off[2] : 0.0f);
    }
    if (!isfinite(mag[0]) || !isfinite(mag[1]) || !isfinite(mag[2])) {
        s_stat.n_mag_read_err++;
        return ESP_ERR_INVALID_CRC;
    }
    s_stat.mag_last[0] = mag[0];
    s_stat.mag_last[1] = mag[1];
    s_stat.mag_last[2] = mag[2];
    s_stat.mag_temp_c = MMC_TEMP_OFF_C + MMC_TEMP_LSB_C * (float)b[7];
    return ESP_OK;
}
