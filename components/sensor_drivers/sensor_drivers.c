#include "sensor_drivers.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define DUST_ADC_GPIO 2
#define DUST_LED_GPIO 5
#define DHT22_GPIO 6
#define I2C_SDA_GPIO 7
#define I2C_SCL_GPIO 8

#define SAMPLING_TIME_US 280
#define DELTA_TIME_US 40
#define SLEEP_TIME_US 9680
#define CLEAN_AIR_VOLTAGE 0.6f
#define DUST_DIVIDER_RATIO 1.0f

#define INA219_ADDR 0x40
#define INA219_REG_CONFIG 0x00
#define INA219_REG_SHUNTV 0x01
#define INA219_REG_BUSV 0x02
#define INA219_REG_POWER 0x03
#define INA219_REG_CURRENT 0x04
#define INA219_REG_CALIB 0x05
#define INA219_CONFIG_VALUE 0x399F
#define INA219_CAL_VALUE 4096
#define INA219_CURRENT_LSB_MA 0.1f

#define BH1750_ADDR 0x23
#define BH1750_POWER_ON 0x01
#define BH1750_RESET 0x07
#define BH1750_CONT_HIGH_RES 0x10
#define BH1750_CONVERSION_MS 200

static const char *TAG = "sensor_drivers";

static adc_oneshot_unit_handle_t s_adc_handle;
static adc_channel_t s_dust_channel;
static adc_cali_handle_t s_adc_cali;
static bool s_dust_ready;

static portMUX_TYPE s_dht_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_dht_ready;

static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_ina219;
static bool s_ina_ready;
static i2c_master_dev_handle_t s_bh1750;
static bool s_bh_ready;

static bool adc_calibration_init(adc_unit_t unit, adc_channel_t chan, adc_atten_t atten,
                                 adc_cali_handle_t *out_handle)
{
    esp_err_t ret = ESP_FAIL;
    adc_cali_handle_t handle = NULL;
    (void)chan;

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cfg = {
        .unit_id = unit,
        .chan = chan,
        .atten = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cfg, &handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cfg = {
        .unit_id = unit,
        .atten = atten,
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

static esp_err_t dust_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << DUST_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        return err;
    }
    gpio_set_level(DUST_LED_GPIO, 1);

    adc_unit_t unit;
    err = adc_oneshot_io_to_channel(DUST_ADC_GPIO, &unit, &s_dust_channel);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = unit,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    err = adc_oneshot_new_unit(&unit_cfg, &s_adc_handle);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc_handle, s_dust_channel, &chan_cfg);
    if (err != ESP_OK) {
        adc_oneshot_del_unit(s_adc_handle);
        s_adc_handle = NULL;
        return err;
    }

    if (!adc_calibration_init(unit, s_dust_channel, ADC_ATTEN_DB_12, &s_adc_cali)) {
        ESP_LOGW(TAG, "ADC calibration unavailable, using approximate conversion");
    }

    s_dust_ready = true;
    return ESP_OK;
}

static void read_dust(sensor_sample_t *out)
{
    out->dust_err = ESP_ERR_INVALID_STATE;
    if (!s_dust_ready) {
        return;
    }

    int raw = 0;
    gpio_set_level(DUST_LED_GPIO, 0);
    esp_rom_delay_us(SAMPLING_TIME_US);
    esp_err_t err = adc_oneshot_read(s_adc_handle, s_dust_channel, &raw);
    esp_rom_delay_us(DELTA_TIME_US);
    gpio_set_level(DUST_LED_GPIO, 1);
    esp_rom_delay_us(SLEEP_TIME_US);

    out->dust_raw = raw;
    if (err != ESP_OK) {
        out->dust_err = err;
        return;
    }

    int mv = 0;
    if (s_adc_cali) {
        if (adc_cali_raw_to_voltage(s_adc_cali, raw, &mv) != ESP_OK) {
            mv = raw * 3100 / 4095;
        }
    } else {
        mv = raw * 3100 / 4095;
    }

    out->dust_voltage_v = (mv / 1000.0f) * DUST_DIVIDER_RATIO;
    out->dust_ug_m3 = 170.0f * (out->dust_voltage_v - CLEAN_AIR_VOLTAGE);
    if (out->dust_ug_m3 < 0.0f) {
        out->dust_ug_m3 = 0.0f;
    }

    out->valid |= SENSOR_VAL_DUST;
    out->dust_err = ESP_OK;
}

static esp_err_t dht22_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << DHT22_GPIO,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        return err;
    }
    gpio_set_level(DHT22_GPIO, 1);
    s_dht_ready = true;
    return ESP_OK;
}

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

    gpio_set_level(DHT22_GPIO, 0);
    esp_rom_delay_us(2000);
    gpio_set_level(DHT22_GPIO, 1);
    esp_rom_delay_us(30);

    if (dht_wait_level(0, 100) < 0 ||
        dht_wait_level(1, 100) < 0 ||
        dht_wait_level(0, 100) < 0) {
        result = ESP_ERR_TIMEOUT;
    }

    if (result == ESP_OK) {
        for (int i = 0; i < 40; i++) {
            if (dht_wait_level(1, 100) < 0) {
                result = ESP_ERR_TIMEOUT;
                break;
            }
            int high_us = dht_wait_level(0, 100);
            if (high_us < 0) {
                result = ESP_ERR_TIMEOUT;
                break;
            }

            data[i / 8] <<= 1;
            if (high_us > 40) {
                data[i / 8] |= 1;
            }
        }
    }

    portEXIT_CRITICAL(&s_dht_mux);
    gpio_set_level(DHT22_GPIO, 1);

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

static void read_dht(sensor_sample_t *out)
{
    out->dht_err = ESP_ERR_INVALID_STATE;
    if (!s_dht_ready) {
        return;
    }

    float humidity = 0.0f;
    float temperature = 0.0f;
    esp_err_t err = dht22_read(&humidity, &temperature);
    out->dht_err = err;
    if (err != ESP_OK) {
        return;
    }

    out->temperature_c = temperature;
    out->humidity_pct = humidity;
    out->valid |= SENSOR_VAL_TEMPERATURE | SENSOR_VAL_HUMIDITY;
}

static esp_err_t sensor_i2c_init(void)
{
    if (s_i2c_bus != NULL) {
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = I2C_SDA_GPIO,
        .scl_io_num = I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t ina219_write_reg(uint8_t reg, uint16_t value)
{
    if (s_ina219 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[3] = {reg, (uint8_t)(value >> 8), (uint8_t)(value & 0xFF)};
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
        ESP_LOGW(TAG, "INA219 probe 0x%02X failed: %s (SDA=GPIO%d, SCL=GPIO%d)",
                 INA219_ADDR, esp_err_to_name(err), I2C_SDA_GPIO, I2C_SCL_GPIO);
        return err;
    }

    if (s_ina219 == NULL) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = INA219_ADDR,
            .scl_speed_hz = 100000,
        };
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_ina219);
        if (err != ESP_OK) {
            return err;
        }
    }

    err = ina219_write_reg(INA219_REG_CONFIG, INA219_CONFIG_VALUE);
    if (err != ESP_OK) {
        return err;
    }
    err = ina219_write_reg(INA219_REG_CALIB, INA219_CAL_VALUE);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "INA219 ready at 0x%02X", INA219_ADDR);
    return ESP_OK;
}

typedef struct {
    float bus_v;
    float shunt_mv;
    float load_v;
    float current_ma;
    float power_mw;
} ina219_data_t;

static esp_err_t ina219_read(ina219_data_t *out)
{
    uint16_t raw_shunt;
    uint16_t raw_bus;
    uint16_t raw_current;

    esp_err_t err = ina219_write_reg(INA219_REG_CALIB, INA219_CAL_VALUE);
    if (err != ESP_OK) {
        return err;
    }
    err = ina219_read_reg(INA219_REG_BUSV, &raw_bus);
    if (err != ESP_OK) {
        return err;
    }
    err = ina219_read_reg(INA219_REG_SHUNTV, &raw_shunt);
    if (err != ESP_OK) {
        return err;
    }
    err = ina219_read_reg(INA219_REG_CURRENT, &raw_current);
    if (err != ESP_OK) {
        return err;
    }

    out->bus_v = (float)((raw_bus >> 3) * 4) / 1000.0f;
    out->shunt_mv = (float)(int16_t)raw_shunt * 0.01f;
    out->load_v = out->bus_v + out->shunt_mv / 1000.0f;
    out->current_ma = (float)(int16_t)raw_current * INA219_CURRENT_LSB_MA;
    out->power_mw = out->bus_v * out->current_ma;
    return ESP_OK;
}

static void read_ina(sensor_sample_t *out)
{
    out->ina_err = ESP_ERR_INVALID_STATE;
    if (!s_ina_ready) {
        esp_err_t err = ina219_init();
        if (err != ESP_OK) {
            out->ina_err = err;
            return;
        }
        s_ina_ready = true;
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    ina219_data_t ina;
    esp_err_t err = ina219_read(&ina);
    if (err != ESP_OK) {
        s_ina_ready = false;
        out->ina_err = err;
        return;
    }

    out->ina_bus_v = ina.bus_v;
    out->ina_shunt_mv = ina.shunt_mv;
    out->voltage_v = ina.load_v;
    out->current_a = ina.current_ma / 1000.0f;
    out->power_w = ina.power_mw / 1000.0f;
    out->valid |= SENSOR_VAL_VOLTAGE | SENSOR_VAL_CURRENT | SENSOR_VAL_POWER;
    out->ina_err = ESP_OK;
}

static esp_err_t bh1750_init(void)
{
    esp_err_t err = sensor_i2c_init();
    if (err != ESP_OK) {
        return err;
    }

    err = i2c_master_probe(s_i2c_bus, BH1750_ADDR, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BH1750 probe 0x%02X failed: %s (SDA=GPIO%d, SCL=GPIO%d)",
                 BH1750_ADDR, esp_err_to_name(err), I2C_SDA_GPIO, I2C_SCL_GPIO);
        return err;
    }

    if (s_bh1750 == NULL) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = BH1750_ADDR,
            .scl_speed_hz = 100000,
        };
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_bh1750);
        if (err != ESP_OK) {
            return err;
        }
    }

    const uint8_t commands[] = {
        BH1750_POWER_ON,
        BH1750_RESET,
        BH1750_CONT_HIGH_RES,
    };
    for (size_t i = 0; i < sizeof(commands); i++) {
        err = i2c_master_transmit(s_bh1750, &commands[i], 1, 100);
        if (err != ESP_OK) {
            return err;
        }
    }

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

    uint8_t rx[2];
    esp_err_t err = i2c_master_receive(s_bh1750, rx, sizeof(rx), 100);
    if (err == ESP_OK) {
        uint16_t raw = ((uint16_t)rx[0] << 8) | rx[1];
        *lux = raw / 1.2f;
    }
    return err;
}

static void read_light(sensor_sample_t *out)
{
    out->light_err = ESP_ERR_INVALID_STATE;
    if (!s_bh_ready) {
        esp_err_t err = bh1750_init();
        if (err != ESP_OK) {
            out->light_err = err;
            return;
        }
        s_bh_ready = true;
    }

    float lux = 0.0f;
    esp_err_t err = bh1750_read(&lux);
    if (err != ESP_OK) {
        s_bh_ready = false;
        out->light_err = err;
        return;
    }

    out->illuminance_lux = lux;
    out->valid |= SENSOR_VAL_ILLUMINANCE;
    out->light_err = ESP_OK;
}

esp_err_t sensor_drivers_init(void)
{
    esp_err_t first_err = ESP_OK;
    esp_err_t err;

    err = dust_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Dust sensor init failed: %s", esp_err_to_name(err));
        first_err = err;
    }

    err = dht22_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DHT22 init failed: %s", esp_err_to_name(err));
        if (first_err == ESP_OK) {
            first_err = err;
        }
    }

    err = ina219_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "INA219 init failed: %s", esp_err_to_name(err));
        if (first_err == ESP_OK) {
            first_err = err;
        }
    } else {
        s_ina_ready = true;
    }

    err = bh1750_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BH1750 init failed: %s", esp_err_to_name(err));
        if (first_err == ESP_OK) {
            first_err = err;
        }
    } else {
        s_bh_ready = true;
    }

    return first_err;
}

esp_err_t sensor_drivers_read(sensor_sample_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));
    out->dust_err = ESP_ERR_INVALID_STATE;
    out->dht_err = ESP_ERR_INVALID_STATE;
    out->ina_err = ESP_ERR_INVALID_STATE;
    out->light_err = ESP_ERR_INVALID_STATE;

    read_dust(out);
    read_dht(out);
    read_ina(out);
    read_light(out);

    return ESP_OK;
}
