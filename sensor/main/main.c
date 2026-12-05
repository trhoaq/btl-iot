/*
 * ESP-IDF (>= 5.2): Dust sensor (analog) + DHT22 + INA219 + BH1750
 *
 *  - Dust sensor Vo  : GPIO 2 (ADC)
 *  - Dust sensor LED : GPIO 5 (đổi bằng DUST_LED_GPIO nếu cần)
 *  - DHT22 DATA      : GPIO 6  (cần pull-up 10k lên 3V3)
 *  - INA219/BH1750 SDA : GPIO 7 (shared I2C bus)
 *  - INA219/BH1750 SCL : GPIO 8
 *  - BH1750 VCC/GND   : 3V3/GND; ADDR LOW = 0x23, HIGH = 0x5C
 */

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "MAIN";

/* ===================== PIN CONFIG ===================== */
#define DUST_ADC_GPIO     2
#define DUST_LED_GPIO     5     /* chân điều khiển LED của cảm biến bụi (active LOW) */
#define DHT22_GPIO        6
#define I2C_SDA_GPIO      7
#define I2C_SCL_GPIO      8

/* ===================== DUST SENSOR ===================== */
#define SAMPLING_TIME_US  280
#define DELTA_TIME_US     40
#define SLEEP_TIME_US     9680

/* Điện áp không khí sạch (V) - cần hiệu chỉnh thực tế */
#define CLEAN_AIR_VOLTAGE 0.6f

/*
 * Hệ số cầu chia áp cho ngõ Vo.
 * ADC của ESP32 chỉ đo tối đa ~3.1V, nếu Vo của cảm biến có thể vượt mức này
 * thì dùng cầu chia áp (vd 2 điện trở bằng nhau -> ratio = 2.0).
 * Không dùng cầu chia áp -> để 1.0
 */
#define DUST_DIVIDER_RATIO 1.0f

static adc_oneshot_unit_handle_t s_adc_handle;
static adc_channel_t             s_dust_channel;
static adc_cali_handle_t         s_adc_cali = NULL;

static int   voMeasured    = 0;
static float calcVoltage   = 0;
static float dustDensity   = 0;

static bool adc_calibration_init(adc_unit_t unit, adc_channel_t chan, adc_atten_t atten,
                                 adc_cali_handle_t *out_handle)
{
    esp_err_t ret = ESP_FAIL;
    adc_cali_handle_t handle = NULL;
    (void)chan;

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cfg = {
        .unit_id  = unit,
        .chan     = chan,
        .atten    = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cfg, &handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cfg = {
        .unit_id  = unit,
        .atten    = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_cali_create_scheme_line_fitting(&cfg, &handle);
#endif

    if (ret == ESP_OK) {
        *out_handle = handle;
        return true;
    }
    return false;
}

static void dust_init(void)
{
    /* LED pin */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << DUST_LED_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(DUST_LED_GPIO, 1);   /* LED tắt */

    /* ADC: tự tìm unit/channel từ số GPIO */
    adc_unit_t unit;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(DUST_ADC_GPIO, &unit, &s_dust_channel));

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id  = unit,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &s_adc_handle));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc_handle, s_dust_channel, &chan_cfg));

    if (!adc_calibration_init(unit, s_dust_channel, ADC_ATTEN_DB_12, &s_adc_cali)) {
        ESP_LOGW(TAG, "ADC calibration không khả dụng, dùng quy đổi gần đúng");
    }
}

/* Port từ hàm Arduino readDust() */
static void readDust(void)
{
    gpio_set_level(DUST_LED_GPIO, 0);            /* digitalWrite(ledPower, LOW) */
    esp_rom_delay_us(SAMPLING_TIME_US);

    adc_oneshot_read(s_adc_handle, s_dust_channel, &voMeasured);   /* analogRead */

    esp_rom_delay_us(DELTA_TIME_US);
    gpio_set_level(DUST_LED_GPIO, 1);            /* digitalWrite(ledPower, HIGH) */
    esp_rom_delay_us(SLEEP_TIME_US);

    /* raw -> mV tại chân ADC */
    int mv = 0;
    if (s_adc_cali) {
        adc_cali_raw_to_voltage(s_adc_cali, voMeasured, &mv);
    } else {
        mv = voMeasured * 3100 / 4095;           /* gần đúng với atten 12dB */
    }

    /* tương đương voMeasured * (5.0/1024.0) trên Arduino, có bù cầu chia áp */
    calcVoltage = (mv / 1000.0f) * DUST_DIVIDER_RATIO;

    dustDensity = 170.0f * (calcVoltage - CLEAN_AIR_VOLTAGE);

    if (dustDensity < 0) {
        dustDensity = 0;
    }
}

/* ===================== DHT22 ===================== */
static portMUX_TYPE s_dht_mux = portMUX_INITIALIZER_UNLOCKED;

static void dht22_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << DHT22_GPIO,
        .mode         = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(DHT22_GPIO, 1);
}

/* Chờ đến khi chân đạt mức `level`, trả về thời gian chờ (us), -1 nếu timeout */
static int dht_wait_level(int level, int timeout_us)
{
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(DHT22_GPIO) != level) {
        if ((esp_timer_get_time() - start) > timeout_us) {
            return -1;
        }
    }
    return (int)(esp_timer_get_time() - start);
}

static esp_err_t dht22_read(float *humidity, float *temperature)
{
    uint8_t data[5] = {0};
    esp_err_t result = ESP_OK;

    portENTER_CRITICAL(&s_dht_mux);

    /* Start signal: kéo thấp >= 1ms rồi thả */
    gpio_set_level(DHT22_GPIO, 0);
    esp_rom_delay_us(2000);
    gpio_set_level(DHT22_GPIO, 1);
    esp_rom_delay_us(30);

    /* Response: LOW 80us, HIGH 80us */
    if (dht_wait_level(0, 100) < 0 ||
        dht_wait_level(1, 100) < 0 ||
        dht_wait_level(0, 100) < 0) {
        result = ESP_ERR_TIMEOUT;
    }

    /* 40 bit dữ liệu: LOW 50us, rồi HIGH 26-28us (bit 0) hoặc 70us (bit 1) */
    if (result == ESP_OK) {
        for (int i = 0; i < 40; i++) {
            if (dht_wait_level(1, 100) < 0) { result = ESP_ERR_TIMEOUT; break; }
            int high_us = dht_wait_level(0, 100);
            if (high_us < 0)                { result = ESP_ERR_TIMEOUT; break; }

            data[i / 8] <<= 1;
            if (high_us > 40) {
                data[i / 8] |= 1;
            }
        }
    }

    portEXIT_CRITICAL(&s_dht_mux);

    if (result != ESP_OK) {
        return result;
    }

    uint8_t sum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (sum != data[4]) {
        return ESP_ERR_INVALID_CRC;
    }

    *humidity = (float)((data[0] << 8) | data[1]) / 10.0f;

    int16_t t = ((data[2] & 0x7F) << 8) | data[3];
    float temp = t / 10.0f;
    if (data[2] & 0x80) {
        temp = -temp;
    }
    *temperature = temp;

    return ESP_OK;
}

/* ===================== SHARED I2C BUS ===================== */
static i2c_master_bus_handle_t s_i2c_bus;

static esp_err_t sensor_i2c_init(void)
{
    if (s_i2c_bus != NULL) {
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port          = I2C_NUM_0,
        .sda_io_num        = I2C_SDA_GPIO,
        .scl_io_num        = I2C_SCL_GPIO,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
    }
    return err;
}

/* ===================== INA219 ===================== */
#define INA219_ADDR          0x40
#define INA219_REG_CONFIG    0x00
#define INA219_REG_SHUNTV    0x01
#define INA219_REG_BUSV      0x02
#define INA219_REG_POWER     0x03
#define INA219_REG_CURRENT   0x04
#define INA219_REG_CALIB     0x05

/* 32V, gain /8 (320mV), ADC 12-bit, continuous shunt + bus */
#define INA219_CONFIG_VALUE  0x399F
/* Rshunt = 0.1 ohm, Current_LSB = 0.1 mA -> Cal = 0.04096 / (0.0001 * 0.1) = 4096 */
#define INA219_CAL_VALUE     4096
#define INA219_CURRENT_LSB_MA 0.1f

static i2c_master_dev_handle_t s_ina219;

static esp_err_t ina219_write_reg(uint8_t reg, uint16_t value)
{
    if (s_ina219 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[3] = { reg, (uint8_t)(value >> 8), (uint8_t)(value & 0xFF) };
    return i2c_master_transmit(s_ina219, buf, sizeof(buf), 100);
}

static esp_err_t ina219_read_reg(uint8_t reg, uint16_t *value)
{
    if (s_ina219 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t rx[2];
    esp_err_t err = i2c_master_transmit_receive(s_ina219, &reg, 1, rx, 2, 100);
    if (err == ESP_OK) {
        *value = ((uint16_t)rx[0] << 8) | rx[1];
    }
    return err;
}

static esp_err_t ina219_init(void)
{
    esp_err_t err = sensor_i2c_init();
    if (err != ESP_OK) {
        return err;
    }

    err = i2c_master_probe(s_i2c_bus, INA219_ADDR, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "INA219 probe 0x%02X failed: %s (SDA=GPIO%d, SCL=GPIO%d). "
                 "Check VCC/GND, SDA/SCL wiring, address jumpers and pull-ups to 3.3V.",
                 INA219_ADDR, esp_err_to_name(err), I2C_SDA_GPIO, I2C_SCL_GPIO);
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = INA219_ADDR,
        .scl_speed_hz    = 100000,
    };
    if (s_ina219 == NULL) {
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_ina219);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "INA219 add device failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    err = ina219_write_reg(INA219_REG_CONFIG, INA219_CONFIG_VALUE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "INA219 config write failed: %s", esp_err_to_name(err));
        return err;
    }
    err = ina219_write_reg(INA219_REG_CALIB, INA219_CAL_VALUE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "INA219 calibration write failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "INA219 ready at 0x%02X", INA219_ADDR);
    return ESP_OK;
}

typedef struct {
    float bus_v;      /* V  */
    float shunt_mv;   /* mV */
    float load_v;     /* V  */
    float current_ma; /* mA */
    float power_mw;   /* mW */
} ina219_data_t;

static esp_err_t ina219_read(ina219_data_t *out)
{
    uint16_t raw_shunt, raw_bus, raw_current;
    esp_err_t err;

    /* Ghi lại calib phòng khi INA219 bị reset do quá tải */
    err = ina219_write_reg(INA219_REG_CALIB, INA219_CAL_VALUE);
    if (err != ESP_OK) return err;

    err = ina219_read_reg(INA219_REG_BUSV, &raw_bus);
    if (err != ESP_OK) return err;
    err = ina219_read_reg(INA219_REG_SHUNTV, &raw_shunt);
    if (err != ESP_OK) return err;
    err = ina219_read_reg(INA219_REG_CURRENT, &raw_current);
    if (err != ESP_OK) return err;

    out->bus_v      = (float)((raw_bus >> 3) * 4) / 1000.0f;       /* LSB 4 mV */
    out->shunt_mv   = (float)(int16_t)raw_shunt * 0.01f;           /* LSB 10 uV */
    out->load_v     = out->bus_v + out->shunt_mv / 1000.0f;
    out->current_ma = (float)(int16_t)raw_current * INA219_CURRENT_LSB_MA;
    out->power_mw   = out->bus_v * out->current_ma;
    return ESP_OK;
}

/* ===================== BH1750 ===================== */
#define BH1750_ADDR              0x23 /* Set to 0x5C if ADDR is HIGH. */
#define BH1750_POWER_ON          0x01
#define BH1750_RESET             0x07
#define BH1750_CONT_HIGH_RES     0x10
#define BH1750_CONVERSION_MS     200 /* H-resolution: max 180 ms at default MTreg. */

static i2c_master_dev_handle_t s_bh1750;

static esp_err_t bh1750_init(void)
{
    esp_err_t err = sensor_i2c_init();
    if (err != ESP_OK) {
        return err;
    }

    err = i2c_master_probe(s_i2c_bus, BH1750_ADDR, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BH1750 probe 0x%02X failed: %s (SDA=GPIO%d, SCL=GPIO%d). "
                 "Check 3.3V/GND, wiring, ADDR and pull-ups.",
                 BH1750_ADDR, esp_err_to_name(err), I2C_SDA_GPIO, I2C_SCL_GPIO);
        return err;
    }

    if (s_bh1750 == NULL) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address  = BH1750_ADDR,
            .scl_speed_hz    = 100000,
        };
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_bh1750);
        if (err != ESP_OK) {
            return err;
        }
    }

    /* Reset is accepted only after power-on. Send each instruction separately. */
    const uint8_t commands[] = {
        BH1750_POWER_ON, BH1750_RESET, BH1750_CONT_HIGH_RES,
    };
    for (size_t i = 0; i < sizeof(commands); i++) {
        err = i2c_master_transmit(s_bh1750, &commands[i], 1, 100);
        if (err != ESP_OK) {
            return err;
        }
    }

    /* Also wait after reconnecting, so the first sample is valid. */
    vTaskDelay(pdMS_TO_TICKS(BH1750_CONVERSION_MS));
    ESP_LOGI(TAG, "BH1750 ready at 0x%02X", BH1750_ADDR);
    return ESP_OK;
}

static esp_err_t bh1750_read(float *lux)
{
    if (lux == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_bh1750 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* BH1750 returns two bytes directly; it has no register address to send. */
    uint8_t rx[2];
    esp_err_t err = i2c_master_receive(s_bh1750, rx, sizeof(rx), 100);
    if (err == ESP_OK) {
        uint16_t raw = ((uint16_t)rx[0] << 8) | rx[1];
        *lux = raw / 1.2f; /* H-resolution mode, default MTreg = 69. */
    }
    return err;
}

/* ===================== MAIN ===================== */
void app_main(void)
{
    dust_init();
    dht22_init();

    esp_err_t ina_err = ina219_init();
    if (ina_err != ESP_OK) {
        ESP_LOGE(TAG, "INA219 init lỗi: %s", esp_err_to_name(ina_err));
    }

    esp_err_t light_err = bh1750_init();
    if (light_err != ESP_OK) {
        ESP_LOGW(TAG, "BH1750 init failed: %s", esp_err_to_name(light_err));
    }

    /* DHT22 cần >= 2s giữa 2 lần đọc */
    vTaskDelay(pdMS_TO_TICKS(2000));

    while (1) {
        /* ---- Bụi ---- */
        readDust();
        printf("[DUST]   raw=%d | Vo=%.3f V | density=%.1f ug/m3\n",
               voMeasured, calcVoltage, dustDensity);

        /* ---- DHT22 ---- */
        float hum = 0, temp = 0;
        esp_err_t dht_err = dht22_read(&hum, &temp);
        if (dht_err == ESP_OK) {
            printf("[DHT22]  Temp=%.1f C | Humidity=%.1f %%\n", temp, hum);
        } else {
            printf("[DHT22]  Doc loi: %s\n", esp_err_to_name(dht_err));
        }

        /* ---- INA219 ---- */
        ina219_data_t ina;
        if (ina_err != ESP_OK) {
            ina_err = ina219_init();
            if (ina_err == ESP_OK) {
                /* Allow the first shunt + bus conversion after configuration. */
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }
        if (ina_err == ESP_OK) {
            ina_err = ina219_read(&ina);
        }
        if (ina_err == ESP_OK) {
            printf("[INA219] Bus=%.3f V | Shunt=%.2f mV | Load=%.3f V | I=%.1f mA | P=%.1f mW\n",
                   ina.bus_v, ina.shunt_mv, ina.load_v, ina.current_ma, ina.power_mw);
        } else {
            printf("[INA219] Unavailable: %s; retrying next cycle\n", esp_err_to_name(ina_err));
        }

        /* ---- BH1750 ---- */
        float lux = 0;
        if (light_err != ESP_OK) {
            light_err = bh1750_init();
        }
        if (light_err == ESP_OK) {
            light_err = bh1750_read(&lux);
        }
        if (light_err == ESP_OK) {
            printf("[BH1750] Light=%.1f lux\n", lux);
        } else {
            printf("[BH1750] Unavailable: %s; retrying next cycle\n", esp_err_to_name(light_err));
        }

        printf("--------------------------------------------------------------\n");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
