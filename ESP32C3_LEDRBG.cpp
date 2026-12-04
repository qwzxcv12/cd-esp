/**
 * ============================================================================
 * TRÌNH DIỄN ĐỒ HỌA MA TRẬN 16x16 FULL RGB + ÂM THANH RETRO ES8388 (ESP32-C3)
 * - MÀN HÌNH: 4x HOLTEK HT16D35A + PI4IOE5V6416 (CLK=1, DIO=0, SDA=20, SCL=21)
 * - ÂM THANH: EVEREST SEMI ES8388 DAC (MCLK=8, BCLK=5, DOUT=6, WS=7, I2C=20/21)
 * ============================================================================
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "font16x16.h"
#include "voice_bank.h"

// --- CẤU HÌNH CHÂN SPI CHO HT16D35A ---
#define PIN_CLK         GPIO_NUM_1
#define PIN_DIO         GPIO_NUM_0

// --- CẤU HÌNH I2S CHO ES8388 DAC ---
#define PIN_I2S_MCLK    GPIO_NUM_8
#define PIN_I2S_BCLK    GPIO_NUM_5
#define PIN_I2S_DOUT    GPIO_NUM_6
#define PIN_I2S_WS      GPIO_NUM_7
#define I2S_SAMPLE_RATE 48000
#define AUDIO_NOTE_TEST_ONLY 1
#define AUDIO_ALIEN_VOICE_TEST 1

// --- I2C BUS CHUNG (PI4IOE5V6416 & ES8388) ---
#define I2C_PORT_NUM    I2C_NUM_0
#define I2C_FREQ_HZ     25000

#define NUM_ICS         4
#define NUM_ROWS_PER_IC 28

// CS1 -> Bit 3, CS2 -> Bit 2, CS3 -> Bit 1, CS4 -> Bit 0
static const uint8_t CS_BITS[NUM_ICS] = {3, 2, 1, 0};

static uint8_t s_i2c_addr = 0x20;
static bool s_i2c_ready = false;
static uint8_t s_port0_state = 0xFF;

static uint8_t s_es8388_addr = 0x10;
static bool s_es8388_ready = false;
static bool s_es8388_inited = false;
static gpio_num_t s_mclk_pin = PIN_I2S_MCLK;
static SemaphoreHandle_t s_i2c_mutex = NULL;

static inline bool i2c_lock(uint32_t timeout_ms = 200) {
    return !s_i2c_mutex || (xSemaphoreTakeRecursive(s_i2c_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE);
}

static inline void i2c_unlock(void) {
    if (s_i2c_mutex) xSemaphoreGiveRecursive(s_i2c_mutex);
}

static i2s_chan_handle_t s_tx_handle = NULL;
static uint8_t fb[NUM_ICS][NUM_ROWS_PER_IC];

#define LOG_DIRECT(fmt, ...) do { \
    esp_rom_printf(fmt, ##__VA_ARGS__); \
} while(0)

static inline void delay_us(uint32_t us) {
    esp_rom_delay_us(us);
}

// Bảng Sin 256 mẫu chuẩn 16-bit
static const int16_t SINE_TABLE[256] = {
    0, 804, 1607, 2410, 3211, 4011, 4807, 5601, 6392, 7179, 7961, 8739, 9511, 10278, 11038, 11792,
    12539, 13278, 14009, 14732, 15446, 16150, 16845, 17530, 18204, 18867, 19519, 20159, 20787, 21402, 22004, 22594,
    23169, 23731, 24278, 24811, 25329, 25831, 26318, 26789, 27244, 27683, 28105, 28510, 28897, 29268, 29621, 29955,
    30272, 30571, 30851, 31113, 31356, 31580, 31785, 31970, 32137, 32284, 32412, 32520, 32609, 32678, 32727, 32757,
    32767, 32757, 32727, 32678, 32609, 32520, 32412, 32284, 32137, 31970, 31785, 31580, 31356, 31113, 30851, 30571,
    30272, 29955, 29621, 29268, 28897, 28510, 28105, 27683, 27244, 26789, 26318, 25831, 25329, 24811, 24278, 23731,
    23169, 22594, 22004, 21402, 20787, 20159, 19519, 18867, 18204, 17530, 16845, 16150, 15446, 14732, 14009, 13278,
    12539, 11792, 11038, 10278, 9511, 8739, 7961, 7179, 6392, 5601, 4807, 4011, 3211, 2410, 1607, 804,
    0, -804, -1607, -2410, -3211, -4011, -4807, -5601, -6392, -7179, -7961, -8739, -9511, -10278, -11038, -11792,
    -12539, -13278, -14009, -14732, -15446, -16150, -16845, -17530, -18204, -18867, -19519, -20159, -20787, -21402, -22004, -22594,
    -23169, -23731, -24278, -24811, -25329, -25831, -26318, -26789, -27244, -27683, -28105, -28510, -28897, -29268, -29621, -29955,
    -30272, -30571, -30851, -31113, -31356, -31580, -31785, -31970, -32137, -32284, -32412, -32520, -32609, -32678, -32727, -32757,
    -32767, -32757, -32727, -32678, -32609, -32520, -32412, -32284, -32137, -31970, -31785, -31580, -31356, -31113, -30851, -30571,
    -30272, -29955, -29621, -29268, -28897, -28510, -28105, -27683, -27244, -26789, -26318, -25831, -25329, -24811, -24278, -23731,
    -23169, -22594, -22004, -21402, -20787, -20159, -19519, -18867, -18204, -17530, -16845, -16150, -15446, -14732, -14009, -13278,
    -12539, -11792, -11038, -10278, -9511, -8739, -7961, -7179, -6392, -5601, -4807, -4011, -3211, -2410, -1607, -804
};

// ============================================================================
// GIAO TIẾP I2C: PI4IOE5V6416 & ES8388
// ============================================================================
static esp_err_t i2c_read_reg_dev(uint8_t dev_addr, uint8_t reg, uint8_t *val) {
    if (!val) return ESP_FAIL;
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_master_write_read_device(I2C_PORT_NUM, dev_addr, &reg, 1, val, 1, pdMS_TO_TICKS(40));
    i2c_unlock();
    return err;
}

static esp_err_t i2c_write_reg_dev(uint8_t dev_addr, uint8_t reg, uint8_t val) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    uint8_t buf[2] = {reg, val};
    esp_err_t err = i2c_master_write_to_device(I2C_PORT_NUM, dev_addr, buf, 2, pdMS_TO_TICKS(40));
    i2c_unlock();
    return err;
}

static esp_err_t i2c_read_bytes_dev(uint8_t dev_addr, uint8_t reg, uint8_t *buf, size_t len) {
    if (!buf || len == 0) return ESP_FAIL;
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_master_write_read_device(I2C_PORT_NUM, dev_addr, &reg, 1, buf, len, pdMS_TO_TICKS(40));
    i2c_unlock();
    return err;
}

static esp_err_t pi4ioe_read_byte(uint8_t reg, uint8_t *val) {
    if (!s_i2c_ready || !val) return ESP_FAIL;
    return i2c_read_reg_dev(s_i2c_addr, reg, val);
}

static esp_err_t i2c_write_byte(uint8_t reg, uint8_t val) {
    if (!s_i2c_ready) return ESP_FAIL;
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    uint8_t buf[2] = {reg, val};
    esp_err_t err = i2c_master_write_to_device(I2C_PORT_NUM, s_i2c_addr, buf, 2, pdMS_TO_TICKS(30));
    i2c_unlock();
    if (err != ESP_OK) {
        static int s_pi_errs = 0;
        if (s_pi_errs < 5) {
            s_pi_errs++;
            LOG_DIRECT("[PI4IOE] Loi I2C 0x%02X=0x%02X (%s)\r\n", reg, val, esp_err_to_name(err));
        }
    }
    return err;
}

static esp_err_t es8388_write_reg(uint8_t reg, uint8_t val) {
    if (!s_es8388_ready) return ESP_FAIL;
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    uint8_t buf[2] = {reg, val};
    esp_err_t err = i2c_master_write_to_device(I2C_PORT_NUM, s_es8388_addr, buf, 2, pdMS_TO_TICKS(50));
    i2c_unlock();
    if (err != ESP_OK) {
        LOG_DIRECT("[ES8388] Loi ghi thanh ghi 0x%02X=0x%02X (%s)\r\n", reg, val, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t es8388_read_reg(uint8_t reg, uint8_t *val) {
    if (!s_es8388_ready || !val) return ESP_FAIL;
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_master_write_read_device(I2C_PORT_NUM, s_es8388_addr, &reg, 1, val, 1, pdMS_TO_TICKS(50));
    i2c_unlock();
    return err;
}

static inline void cs_select(uint8_t ic_idx) {
    if (ic_idx >= NUM_ICS || !s_i2c_ready) return;
    s_port0_state &= ~(1 << CS_BITS[ic_idx]);
    i2c_write_byte(0x02, s_port0_state);
    delay_us(2);
}

static inline void cs_deselect(uint8_t ic_idx) {
    if (ic_idx >= NUM_ICS || !s_i2c_ready) return;
    s_port0_state |= (1 << CS_BITS[ic_idx]);
    i2c_write_byte(0x02, s_port0_state);
    delay_us(2);
}

static void write_byte(uint8_t data) {
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(PIN_CLK, 0);
        gpio_set_level(PIN_DIO, (data & (1 << i)) ? 1 : 0);
        delay_us(2);
        gpio_set_level(PIN_CLK, 1);
        delay_us(2);
    }
    gpio_set_level(PIN_CLK, 0);
    delay_us(1);
}

static void send_cmd_1b(uint8_t ic_idx, uint8_t cmd) {
    if (ic_idx >= NUM_ICS) return;
    cs_select(ic_idx);
    write_byte(cmd);
    cs_deselect(ic_idx);
}

static void send_cmd_2b(uint8_t ic_idx, uint8_t cmd, uint8_t p1) {
    if (ic_idx >= NUM_ICS) return;
    cs_select(ic_idx);
    write_byte(cmd);
    write_byte(p1);
    cs_deselect(ic_idx);
}

static void send_cmd_5b(uint8_t ic_idx, uint8_t cmd, uint8_t p1, uint8_t p2, uint8_t p3, uint8_t p4) {
    if (ic_idx >= NUM_ICS) return;
    cs_select(ic_idx);
    write_byte(cmd);
    write_byte(p1);
    write_byte(p2);
    write_byte(p3);
    write_byte(p4);
    cs_deselect(ic_idx);
}

static void fb_clear(void) {
    memset(fb, 0, sizeof(fb));
}

static void fb_render(void) {
    if (!s_i2c_ready) return;
    for (uint8_t ic = 0; ic < NUM_ICS; ic++) {
        cs_select(ic);
        write_byte(0x80); // CMD_WRITE_DDRAM
        write_byte(0x00);
        for (int r = 0; r < NUM_ROWS_PER_IC; r++) {
            write_byte(fb[ic][r]);
        }
        cs_deselect(ic);
    }
}

static void init_ht16d35a(uint8_t ic_idx) {
    send_cmd_1b(ic_idx, 0xCC); // Soft reset
    delay_us(100);
    send_cmd_1b(ic_idx, 0x00);
    vTaskDelay(pdMS_TO_TICKS(10));

    send_cmd_2b(ic_idx, 0x31, 0x01); // Binary mode
    send_cmd_2b(ic_idx, 0x32, 0x07); // 8 COM
    send_cmd_2b(ic_idx, 0x34, 0x01); // Cascade master
    send_cmd_2b(ic_idx, 0x35, 0x00);
    send_cmd_2b(ic_idx, 0x36, 0x03); // Current ratio an toan, tranh sut ap
    send_cmd_2b(ic_idx, 0x37, 0x18); // Global brightness ro net, em nguon
    send_cmd_2b(ic_idx, 0x38, 0x00);
    send_cmd_2b(ic_idx, 0x20, 0x00);
    send_cmd_2b(ic_idx, 0x41, 0xFF);
    send_cmd_5b(ic_idx, 0x42, 0xFF, 0xFF, 0xFF, 0xFF);

    cs_select(ic_idx);
    write_byte(0x80);
    write_byte(0x00);
    for (int r = 0; r < NUM_ROWS_PER_IC; r++) write_byte(0x00);
    cs_deselect(ic_idx);

    send_cmd_2b(ic_idx, 0x35, 0x03); // System on + Display on
    LOG_DIRECT("[HT16D35A] IC %d khoi tao OK!\r\n", ic_idx + 1);
}

static bool probe_i2c_addr(uint8_t addr) {
    if (!i2c_lock()) return false;
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_PORT_NUM, cmd, pdMS_TO_TICKS(40));
    i2c_cmd_link_delete(cmd);
    i2c_unlock();
    return (ret == ESP_OK);
}

static bool try_i2c_pair(gpio_num_t sda, gpio_num_t scl) {
    s_i2c_ready = false;
    s_es8388_ready = false;
    i2c_driver_delete(I2C_PORT_NUM);
    vTaskDelay(pdMS_TO_TICKS(10));

    i2c_config_t conf = {};
    conf.mode = I2C_MODE_MASTER;
    conf.sda_io_num = sda;
    conf.scl_io_num = scl;
    conf.sda_pullup_en = GPIO_PULLUP_ENABLE;
    conf.scl_pullup_en = GPIO_PULLUP_ENABLE;
    conf.master.clk_speed = I2C_FREQ_HZ;

    if (i2c_param_config(I2C_PORT_NUM, &conf) != ESP_OK) return false;
    if (i2c_driver_install(I2C_PORT_NUM, conf.mode, 0, 0, 0) != ESP_OK) return false;

    // 1. Kiểm tra nhanh chip PI4IOE5V6416 (0x20 hoặc 0x21)
    if (probe_i2c_addr(0x20)) {
        s_i2c_addr = 0x20;
        s_i2c_ready = true;
        LOG_DIRECT("[I2C] >>> PI4IOE5V6416 san sang tai 0x20 (SDA=%d, SCL=%d) <<<\r\n", sda, scl);
    } else if (probe_i2c_addr(0x21)) {
        s_i2c_addr = 0x21;
        s_i2c_ready = true;
        LOG_DIRECT("[I2C] >>> PI4IOE5V6416 san sang tai 0x21 (SDA=%d, SCL=%d) <<<\r\n", sda, scl);
    }

    // 2. Kiểm tra nhanh chip DAC ES8388 (ưu tiên 0x10 chuẩn, thử lại 1 nhịp nếu chip vừa cấp nguồn)
    for (int retry = 0; retry < 2 && !s_es8388_ready; retry++) {
        if (probe_i2c_addr(0x10)) {
            s_es8388_addr = 0x10;
            s_es8388_ready = true;
            LOG_DIRECT("[I2C] >>> ES8388 DAC san sang tai 0x10 <<<\r\n");
        } else {
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
    if (!s_es8388_ready && probe_i2c_addr(0x11)) {
        s_es8388_addr = 0x11;
        s_es8388_ready = true;
        LOG_DIRECT("[I2C] >>> ES8388 DAC san sang tai 0x11 <<<\r\n");
    }

    return (s_i2c_ready || s_es8388_ready);
}

static void i2c_bus_recover(gpio_num_t sda, gpio_num_t scl) {
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
    gpio_set_direction(sda, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_direction(scl, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(sda, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(scl, GPIO_PULLUP_ONLY);
    gpio_set_level(sda, 1);
    gpio_set_level(scl, 1);
    delay_us(20);
    int sda_before = gpio_get_level(sda);
    int scl_before = gpio_get_level(scl);
    for (int i = 0; i < 9; i++) {
        if (gpio_get_level(sda) == 1) break;
        gpio_set_level(scl, 0);
        delay_us(15);
        gpio_set_level(scl, 1);
        delay_us(15);
    }
    gpio_set_level(sda, 0);
    delay_us(15);
    gpio_set_level(scl, 1);
    delay_us(15);
    gpio_set_level(sda, 1);
    delay_us(20);
    int sda_after = gpio_get_level(sda);
    int scl_after = gpio_get_level(scl);
    LOG_DIRECT("[I2C Bus] Truoc recover: SDA=%d SCL=%d | Sau recover: SDA=%d SCL=%d\r\n",
               sda_before, scl_before, sda_after, scl_after);
}

static void scan_and_init_i2c(void) {
    if (!i2c_lock(500)) return;
    i2c_bus_recover(GPIO_NUM_20, GPIO_NUM_21);
    if (!try_i2c_pair(GPIO_NUM_20, GPIO_NUM_21) || !s_i2c_ready) {
        LOG_DIRECT("[I2C] Dang cho ket noi chip PI4IOE5V6416 / ES8388...\r\n");
        i2c_unlock();
        return;
    }

    s_port0_state = 0xFF;
    i2c_write_byte(0x02, s_port0_state); // Output Port 0 = 0xFF (CS1..CS4 HIGH)
    i2c_write_byte(0x03, 0xFF);         // Output Port 1 = 0xFF
    i2c_write_byte(0x06, 0x00);         // Config Port 0: OUTPUT
    i2c_write_byte(0x07, 0x00);         // Config Port 1: OUTPUT
    i2c_write_byte(0x4F, 0x00);         // Push-Pull output
    LOG_DIRECT("[I2C] Cau hinh PI4IOE5V6416 Port 0 lam CS1..CS4 thanh cong!\r\n");
    i2c_unlock();
}

static const char *guess_3axis_name(uint8_t addr, uint8_t r00, bool ok00, uint8_t r01, bool ok01,
                                    uint8_t r0d, bool ok0d, uint8_t r0f, bool ok0f,
                                    uint8_t r75, bool ok75) {
    if (ok0f) {
        if (r0f == 0x33 && (addr == 0x18 || addr == 0x19)) return "LIS3DH / LIS2DH12";
        if (r0f == 0x11 && (addr == 0x18 || addr == 0x19)) return "SC7A20 / SC7A20H";
        if (r0f == 0x14 && (addr == 0x1E || addr == 0x1F)) return "KX022 / KX023";
        if (r0f == 0x3D && (addr == 0x1E || addr == 0x1F)) return "KX132";
        if ((r0f == 0x69 || r0f == 0x6A || r0f == 0x6C) && (addr == 0x6A || addr == 0x6B)) return "LSM6DS3 / LSM6DSL / LSM6DSO";
        if (r0f == 0x44 && (addr == 0x18 || addr == 0x19)) return "LIS2DW12";
    }
    if (ok00) {
        if (r00 == 0xE7 && (addr == 0x12 || addr == 0x13)) return "QMA7981";
        if (r00 == 0x90 && (addr == 0x12 || addr == 0x13)) return "QMA6100P";
        if (r00 == 0xE5 && (addr == 0x53 || addr == 0x1D)) return "ADXL345";
        if (r00 == 0x05 && (addr == 0x6A || addr == 0x6B)) return "QMI8658";
        if (r00 == 0xD1 && (addr == 0x68 || addr == 0x69)) return "BMI160";
        if (r00 == 0x24 && (addr == 0x68 || addr == 0x69)) return "BMI270";
        if (r00 == 0x23 && (addr == 0x0F || addr == 0x1F)) return "STK8321 / STK8BA58";
        if ((r00 == 0x03 || r00 == 0xF9 || r00 == 0xFA) && (addr == 0x18 || addr == 0x19)) return "BMA250 / BMA253 / BMA255";
    }
    if (ok01) {
        if (r01 == 0x13 && (addr == 0x26 || addr == 0x27)) return "DA213 / DA217 / MSA301 / MSA311";
    }
    if (ok0d) {
        if (r0d == 0x2A && (addr == 0x1C || addr == 0x1D)) return "MMA8452Q";
        if (r0d == 0x1A && (addr == 0x1C || addr == 0x1D)) return "MMA8451Q";
    }
    if (ok75 && (addr == 0x68 || addr == 0x69)) {
        if (r75 == 0x68) return "MPU6050";
        if (r75 == 0x70) return "MPU6500";
        if (r75 == 0x19) return "MPU6886";
        if (r75 == 0x71) return "MPU9250";
        if (r75 == 0x67) return "ICM42670-P";
        if (r75 == 0x47) return "ICM42688-P";
        if (r75 == 0x98) return "ICM20689";
    }
    return "Chua ro (xem ma thanh ghi)";
}

static int scan_i2c_extra_devices(const char *phase_tag) {
    int found = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (addr == s_i2c_addr || addr == s_es8388_addr) continue;
        if (probe_i2c_addr(addr)) {
            found++;
            uint8_t r00 = 0, r01 = 0, r0d = 0, r0f = 0, r18 = 0, r3b = 0, r75 = 0, rd0 = 0;
            bool ok00 = (i2c_read_reg_dev(addr, 0x00, &r00) == ESP_OK);
            bool ok01 = (i2c_read_reg_dev(addr, 0x01, &r01) == ESP_OK);
            bool ok0d = (i2c_read_reg_dev(addr, 0x0D, &r0d) == ESP_OK);
            bool ok0f = (i2c_read_reg_dev(addr, 0x0F, &r0f) == ESP_OK);
            bool ok18 = (i2c_read_reg_dev(addr, 0x18, &r18) == ESP_OK);
            bool ok3b = (i2c_read_reg_dev(addr, 0x3B, &r3b) == ESP_OK);
            bool ok75 = (i2c_read_reg_dev(addr, 0x75, &r75) == ESP_OK);
            bool okd0 = (i2c_read_reg_dev(addr, 0xD0, &rd0) == ESP_OK);
            const char *name = guess_3axis_name(addr, r00, ok00, r01, ok01, r0d, ok0d, r0f, ok0f, r75, ok75);
            LOG_DIRECT("[3AXIS @%s] PHAT HIEN I2C 0x%02X -> %s | R00=%02X(%d) R01=%02X(%d) R0D=%02X(%d) R0F=%02X(%d) R18=%02X(%d) R3B=%02X(%d) R75=%02X(%d) RD0=%02X(%d)\r\n",
                       phase_tag, addr, name,
                       r00, ok00, r01, ok01, r0d, ok0d, r0f, ok0f, r18, ok18, r3b, ok3b, r75, ok75, rd0, okd0);
        }
    }
    if (found == 0) {
        LOG_DIRECT("[3AXIS @%s] Khong thay dia chi I2C nao khac ngoai 0x%02X & 0x%02X.\r\n",
                   phase_tag, s_i2c_addr, s_es8388_addr);
    }
    return found;
}

static void probe_3axis_sensor(void) {
    LOG_DIRECT("\r\n================ DO TIM CAM BIEN 3 TRUC & CHAN PI4IOE5V6416 ================\r\n");

    // 1. Quet toan bo I2C o trang thai hien tai (PI4IOE P0_4..P0_7 & P1 = OUTPUT HIGH)
    int f_out_hi = scan_i2c_extra_devices("OUT_HI");

    // 2. Khao sat an toan 12 chan trong tren PI4IOE5V6416 (P0_4..P0_7 va P1_0..P1_7) o che do INPUT
    if (s_i2c_ready) {
        i2c_write_byte(0x06, 0xF0); // P0_0..P0_3 giu OUTPUT (CS1..CS4), P0_4..P0_7 -> INPUT
        i2c_write_byte(0x07, 0xFF); // P1_0..P1_7 -> INPUT

        // 2a. Tha noi (Floating)
        i2c_write_byte(0x46, 0x00);
        i2c_write_byte(0x47, 0x00);
        vTaskDelay(pdMS_TO_TICKS(10));
        uint8_t fl0 = 0, fl1 = 0, pu0 = 0, pu1 = 0, pd0 = 0, pd1 = 0;
        pi4ioe_read_byte(0x00, &fl0);
        pi4ioe_read_byte(0x01, &fl1);

        // 2b. Bat Pull-Up noi
        i2c_write_byte(0x48, 0xFF);
        i2c_write_byte(0x49, 0xFF);
        i2c_write_byte(0x46, 0xF0);
        i2c_write_byte(0x47, 0xFF);
        vTaskDelay(pdMS_TO_TICKS(10));
        pi4ioe_read_byte(0x00, &pu0);
        pi4ioe_read_byte(0x01, &pu1);
        if (f_out_hi == 0) {
            scan_i2c_extra_devices("IN_PU");
        }

        // 2c. Bat Pull-Down noi
        i2c_write_byte(0x48, 0x00);
        i2c_write_byte(0x49, 0x00);
        vTaskDelay(pdMS_TO_TICKS(10));
        pi4ioe_read_byte(0x00, &pd0);
        pi4ioe_read_byte(0x01, &pd1);
        if (f_out_hi == 0) {
            scan_i2c_extra_devices("IN_PD");
        }

        // In bang trang thai tung chan P0_4..P0_7 va P1_0..P1_7
        LOG_DIRECT("[PI4IOE Pins] P0(7..4): FL=0x%02X PU=0x%02X PD=0x%02X | P1(7..0): FL=0x%02X PU=0x%02X PD=0x%02X\r\n",
                   fl0 & 0xF0, pu0 & 0xF0, pd0 & 0xF0, fl1, pu1, pd1);
        for (int b = 4; b < 8; b++) {
            int f = (fl0 >> b) & 1, u = (pu0 >> b) & 1, d = (pd0 >> b) & 1;
            const char *st = (u == 1 && d == 1) ? "KEO CAO NGOAI (3V3/PU)" :
                             (u == 0 && d == 0) ? "KEO THAP NGOAI (GND/LO)" : "THA NOI (HI-Z)";
            LOG_DIRECT("  P0_%d (Pin %d): FL=%d PU=%d PD=%d -> %s\r\n", b, b + 1, f, u, d, st);
        }
        for (int b = 0; b < 8; b++) {
            int f = (fl1 >> b) & 1, u = (pu1 >> b) & 1, d = (pd1 >> b) & 1;
            const char *st = (u == 1 && d == 1) ? "KEO CAO NGOAI (3V3/PU)" :
                             (u == 0 && d == 0) ? "KEO THAP NGOAI (GND/LO)" : "THA NOI (HI-Z)";
            LOG_DIRECT("  P1_%d (Pin %d): FL=%d PU=%d PD=%d -> %s\r\n", b, b + 10, f, u, d, st);
        }

        // Khoi phuc lai trang thai an toan nhu cu (tat pull, OUTPUT HIGH)
        i2c_write_byte(0x46, 0x00);
        i2c_write_byte(0x47, 0x00);
        i2c_write_byte(0x02, s_port0_state);
        i2c_write_byte(0x03, 0xFF);
        i2c_write_byte(0x06, 0x00);
        i2c_write_byte(0x07, 0x00);
    }

    // 3. Kiem tra nhanh 4 chan GPIO trong tren ESP32-C3 (GPIO 2, 3, 4, 10)
    const gpio_num_t spares[4] = {GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_10};
    for (int i = 0; i < 4; i++) {
        gpio_reset_pin(spares[i]);
        gpio_set_direction(spares[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(spares[i], GPIO_PULLUP_ONLY);
        delay_us(50);
        int u = gpio_get_level(spares[i]);
        gpio_set_pull_mode(spares[i], GPIO_PULLDOWN_ONLY);
        delay_us(50);
        int d = gpio_get_level(spares[i]);
        gpio_set_pull_mode(spares[i], GPIO_FLOATING);
        const char *st = (u == 1 && d == 1) ? "KEO CAO NGOAI" :
                         (u == 0 && d == 0) ? "KEO THAP NGOAI" : "THA NOI";
        LOG_DIRECT("  ESP32 GPIO %d: PU=%d PD=%d -> %s\r\n", (int)spares[i], u, d, st);
    }
    LOG_DIRECT("============================================================================\r\n\r\n");
}

// ============================================================================
// DRIVER CAM BIEN GIA TOC 3 TRUC LIS3DH / LIS2DH12 (@ 0x18) + DO CHAN INT/NUT
// ============================================================================
static uint8_t s_lis3dh_addr = 0x18;
static bool s_lis3dh_ready = false;

static int32_t isqrt32(int64_t n) {
    if (n <= 0) return 0;
    int64_t x = n;
    int64_t y = (x + 1) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return (int32_t)x;
}

static bool lis3dh_init_and_probe_int(void) {
    s_lis3dh_ready = false;
    uint8_t who = 0;
    if (i2c_read_reg_dev(0x18, 0x0F, &who) == ESP_OK && who == 0x33) {
        s_lis3dh_addr = 0x18;
    } else if (i2c_read_reg_dev(0x19, 0x0F, &who) == ESP_OK && who == 0x33) {
        s_lis3dh_addr = 0x19;
    } else {
        LOG_DIRECT("[LIS3DH] Khong tim thay cam bien 3 truc (0x18/0x19, WHO=0x%02X)!\r\n", who);
        return false;
    }

    // Cau hinh LIS3DH/LIS2DH12: ODR=100Hz, X/Y/Z ON, BDU=1, +/-2g, High-Res (12-bit)
    i2c_write_reg_dev(s_lis3dh_addr, 0x20, 0x57); // CTRL_REG1: 100Hz, Normal/HR, XYZ enable
    i2c_write_reg_dev(s_lis3dh_addr, 0x21, 0x00); // CTRL_REG2: HPF off
    i2c_write_reg_dev(s_lis3dh_addr, 0x22, 0x00); // CTRL_REG3: INT1 disable
    i2c_write_reg_dev(s_lis3dh_addr, 0x23, 0x88); // CTRL_REG4: BDU=1, FS=+/-2g, HR=1
    i2c_write_reg_dev(s_lis3dh_addr, 0x24, 0x00); // CTRL_REG5
    i2c_write_reg_dev(s_lis3dh_addr, 0x25, 0x00); // CTRL_REG6: INT_POLARITY=0 (active-HIGH, idle=0)
    vTaskDelay(pdMS_TO_TICKS(15));

    // Do chinh xac chan nao noi vao INT1/INT2 cua LIS3DH bang cach dao cuc tinh CTRL_REG6 bit 1 (0x02)
    if (s_i2c_ready) {
        // Giu P0_0..P0_3 lam OUTPUT (CS1..CS4 LED), P0_4..P0_7 & P1_0..P1_7 lam INPUT
        i2c_write_byte(0x06, 0xF0);
        i2c_write_byte(0x07, 0xFF);
        // Bat pull-down noi nhe de chan tha noi giu muc 0 on dinh khi thu dao cuc INT
        i2c_write_byte(0x48, 0x00);
        i2c_write_byte(0x49, 0x00);
        i2c_write_byte(0x46, 0xF0);
        i2c_write_byte(0x47, 0xFF);
        gpio_set_direction(GPIO_NUM_2, GPIO_MODE_INPUT);
        gpio_set_pull_mode(GPIO_NUM_2, GPIO_FLOATING);
        vTaskDelay(pdMS_TO_TICKS(10));

        uint8_t p0_hi = 0, p1_hi = 0, p0_lo = 0, p1_lo = 0;
        pi4ioe_read_byte(0x00, &p0_hi);
        pi4ioe_read_byte(0x01, &p1_hi);
        int g2_hi = gpio_get_level(GPIO_NUM_2);

        // Dao INT_POLARITY -> Active-LOW (idle nhay tu 0 len 1 tren chan INT1/INT2!)
        i2c_write_reg_dev(s_lis3dh_addr, 0x25, 0x02);
        vTaskDelay(pdMS_TO_TICKS(10));
        pi4ioe_read_byte(0x00, &p0_lo);
        pi4ioe_read_byte(0x01, &p1_lo);
        int g2_lo = gpio_get_level(GPIO_NUM_2);

        // Tra lai INT_POLARITY=0 (active-HIGH)
        i2c_write_reg_dev(s_lis3dh_addr, 0x25, 0x00);

        uint8_t diff0 = (p0_hi ^ p0_lo) & 0xF0;
        uint8_t diff1 = (p1_hi ^ p1_lo);
        int int_hits = 0;
        LOG_DIRECT("[LIS3DH INT Test] P0: %02X->%02X (diff=%02X) | P1: %02X->%02X (diff=%02X) | GPIO2: %d->%d\r\n",
                   p0_hi & 0xF0, p0_lo & 0xF0, diff0, p1_hi, p1_lo, diff1, g2_hi, g2_lo);
        for (int b = 4; b < 8; b++) {
            if (diff0 & (1 << b)) {
                LOG_DIRECT("  >>> PHAT HIEN CHAN INT CAM BIEN 3 TRUC: PI4IOE P0_%d (Pin %d) (%d->%d) <<<\r\n",
                           b, b + 1, (p0_hi >> b) & 1, (p0_lo >> b) & 1);
                int_hits++;
            }
        }
        for (int b = 0; b < 8; b++) {
            if (diff1 & (1 << b)) {
                LOG_DIRECT("  >>> PHAT HIEN CHAN INT CAM BIEN 3 TRUC: PI4IOE P1_%d (Pin %d) (%d->%d) <<<\r\n",
                           b, b + 10, (p1_hi >> b) & 1, (p1_lo >> b) & 1);
                int_hits++;
            }
        }
        if (g2_hi != g2_lo) {
            LOG_DIRECT("  >>> PHAT HIEN CHAN INT CAM BIEN 3 TRUC: ESP32 GPIO 2 (%d->%d) <<<\r\n", g2_hi, g2_lo);
            int_hits++;
        }
        if (int_hits == 0) {
            LOG_DIRECT("  [LIS3DH INT Test] Khong thay chan nao doi muc khi dao CTRL_REG6 (INT co the de trong hoac qua dien tro).\r\n");
        }

        // Giu che do INPUT theo doi nut nhan/tin hieu: chi bat pull-down nhe tren cac chan tha noi (P0_5..7, P1_3, P1_6, P1_7)
        i2c_write_byte(0x48, 0x00);
        i2c_write_byte(0x49, 0x00);
        i2c_write_byte(0x46, 0xE0); // Pull-down tren P0_5, P0_6, P0_7 (P0_4 khong keo de doc tin hieu ngoai)
        i2c_write_byte(0x47, 0xC8); // Pull-down tren P1_3, P1_6, P1_7 (P1_0,1,2,4,5 doc nguyen ban)
    }

    s_lis3dh_ready = true;
    LOG_DIRECT("[LIS3DH] Khoi tao thanh cong @ 0x%02X (WHO=0x%02X, 100Hz, +/-2g, HR=12bit)!\r\n", s_lis3dh_addr, who);
    return true;
}

static bool lis3dh_read_xyz_mg(int16_t *x_mg, int16_t *y_mg, int16_t *z_mg, uint8_t raw6_out[6]) {
    if (!s_lis3dh_ready) return false;
    uint8_t buf[6] = {0};
    // 0x28 | 0x80 = 0xA8: doc lien tiep 6 byte OUT_X_L..OUT_Z_H (auto-increment)
    if (i2c_read_bytes_dev(s_lis3dh_addr, 0xA8, buf, 6) != ESP_OK) return false;
    if (raw6_out) memcpy(raw6_out, buf, 6);

    int16_t rx = (int16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    int16_t ry = (int16_t)((uint16_t)buf[2] | ((uint16_t)buf[3] << 8));
    int16_t rz = (int16_t)((uint16_t)buf[4] | ((uint16_t)buf[5] << 8));

    // Chuyen sang milligravity (1g = 16384 LSB o dai +/-2g cho ca 12-bit LIS3DH/LIS2DH12 & 8-bit LIS2DE12)
    if (x_mg) *x_mg = (int16_t)(((int32_t)rx * 1000) / 16384);
    if (y_mg) *y_mg = (int16_t)(((int32_t)ry * 1000) / 16384);
    if (z_mg) *z_mg = (int16_t)(((int32_t)rz * 1000) / 16384);
    return true;
}

// ============================================================================
// DO TU DONG MODULE NFC CR95HFV5 (PI4IOE5V6416 + ESP32-C3 UART 57600 / SPI)
// ============================================================================
static const char *pi_pin_name(int id) {
    static const char *NAMES[16] = {
        "P0_0(Pin1)", "P0_1(Pin2)", "P0_2(Pin3)", "P0_3(Pin4)",
        "P0_4(Pin5)", "P0_5(Pin6)", "P0_6(Pin7)", "P0_7(Pin8)",
        "P1_0(Pin10)", "P1_1(Pin11)", "P1_2(Pin12)", "P1_3(Pin13)",
        "P1_4(Pin14)", "P1_5(Pin15)", "P1_6(Pin16)", "P1_7(Pin17)"
    };
    return (id >= 0 && id < 16) ? NAMES[id] : "?";
}

static uint8_t s_pi_out0 = 0xFF, s_pi_out1 = 0xFF;
static uint8_t s_pi_cfg0 = 0xF0, s_pi_cfg1 = 0xFF;

static void pi_sync_dirs_outs(void) {
    s_pi_out0 = (s_pi_out0 & 0xF0) | (s_port0_state & 0x0F);
    s_pi_cfg0 = (s_pi_cfg0 & 0xF0); // P0_0..P0_3 luon OUTPUT (CS1..CS4 LED)
    s_pi_cfg1 |= (1 << 2);          // P1_2 luon INPUT (LIS3DH INT)
    i2c_write_byte(0x02, s_pi_out0);
    i2c_write_byte(0x03, s_pi_out1);
    i2c_write_byte(0x06, s_pi_cfg0);
    i2c_write_byte(0x07, s_pi_cfg1);
}

static void pi_drive_pin(int id, int level) {
    if (id < 4 || id == 10 || id >= 16) return; // Bao ve CS1..CS4 va P1_2 (LIS3DH INT)
    if (id < 8) {
        if (level) s_pi_out0 |= (1 << id); else s_pi_out0 &= ~(1 << id);
        s_pi_cfg0 &= ~(1 << id);
    } else {
        int b = id - 8;
        if (level) s_pi_out1 |= (1 << b); else s_pi_out1 &= ~(1 << b);
        s_pi_cfg1 &= ~(1 << b);
    }
    pi_sync_dirs_outs();
}

static void pi_release_pin(int id) {
    if (id < 4 || id == 10 || id >= 16) return;
    if (id < 8) s_pi_cfg0 |= (1 << id);
    else s_pi_cfg1 |= (1 << (id - 8));
    pi_sync_dirs_outs();
}

static void read_all_pupd(uint8_t *pu0, uint8_t *pu1, uint8_t *pd0, uint8_t *pd1,
                          uint8_t *epu, uint8_t *epd, int skip_esp_idx) {
    // Doc PU/PD cua PI4IOE5V6416
    i2c_write_byte(0x48, 0xFF); i2c_write_byte(0x49, 0xFF);
    i2c_write_byte(0x46, 0xF0); i2c_write_byte(0x47, 0xFF);
    delay_us(300);
    pi4ioe_read_byte(0x00, pu0);
    pi4ioe_read_byte(0x01, pu1);

    i2c_write_byte(0x48, 0x00); i2c_write_byte(0x49, 0x00);
    delay_us(300);
    pi4ioe_read_byte(0x00, pd0);
    pi4ioe_read_byte(0x01, pd1);

    i2c_write_byte(0x46, 0x00); i2c_write_byte(0x47, 0x00);

    // Doc PU/PD cua 4 chan trong ESP32-C3 (GPIO 2, 3, 4, 10)
    const gpio_num_t eg[4] = {GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_10};
    uint8_t eu = 0, ed = 0;
    for (int i = 0; i < 4; i++) {
        if (i == skip_esp_idx) continue;
        gpio_set_direction(eg[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(eg[i], GPIO_PULLUP_ONLY);
        delay_us(40);
        if (gpio_get_level(eg[i])) eu |= (1 << i);
        gpio_set_pull_mode(eg[i], GPIO_PULLDOWN_ONLY);
        delay_us(40);
        if (gpio_get_level(eg[i])) ed |= (1 << i);
        gpio_set_pull_mode(eg[i], GPIO_FLOATING);
    }
    *epu = eu;
    *epd = ed;
}

static bool cr95hf_try_uart_pair(gpio_num_t tx_pin, gpio_num_t rx_pin, const char *tag) {
    // 1. Gui xung danh thuc IRQ_IN (keo TX thap 200us roi len cao, cho 12ms)
    gpio_reset_pin(tx_pin);
    gpio_reset_pin(rx_pin);
    gpio_set_direction(tx_pin, GPIO_MODE_OUTPUT);
    gpio_set_level(tx_pin, 1);
    delay_us(100);
    gpio_set_level(tx_pin, 0);
    delay_us(250);
    gpio_set_level(tx_pin, 1);
    vTaskDelay(pdMS_TO_TICKS(12));

    // 2. Mo UART_NUM_1 o 57600 8N1 (toc do mac dinh cua CR95HF)
    uart_config_t ucfg = {};
    ucfg.baud_rate = 57600;
    ucfg.data_bits = UART_DATA_8_BITS;
    ucfg.parity    = UART_PARITY_DISABLE;
    ucfg.stop_bits = UART_STOP_BITS_1;
    ucfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    ucfg.source_clk = UART_SCLK_DEFAULT;

    if (uart_driver_install(UART_NUM_1, 256, 0, 0, NULL, 0) != ESP_OK) return false;
    uart_param_config(UART_NUM_1, &ucfg);
    uart_set_pin(UART_NUM_1, tx_pin, rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_flush_input(UART_NUM_1);

    // 3. Gui lenh ECHO (0x55)
    uint8_t echo = 0x55;
    uart_write_bytes(UART_NUM_1, &echo, 1);
    uint8_t rxbuf[32] = {0};
    int n = uart_read_bytes(UART_NUM_1, rxbuf, sizeof(rxbuf), pdMS_TO_TICKS(15));
    bool found = false;
    if (n > 0) {
        LOG_DIRECT("[CR95HF UART @%s] TX=GPIO%d RX=GPIO%d -> ECHO nhan %d byte: %02X %02X %02X\r\n",
                   tag, (int)tx_pin, (int)rx_pin, n, rxbuf[0], (n > 1 ? rxbuf[1] : 0), (n > 2 ? rxbuf[2] : 0));
        if (rxbuf[0] == 0x55) {
            found = true;
            // Gui lenh IDN (0x01 0x00) de doc ten chip CR95HF
            uint8_t idn[2] = {0x01, 0x00};
            uart_flush_input(UART_NUM_1);
            uart_write_bytes(UART_NUM_1, idn, 2);
            memset(rxbuf, 0, sizeof(rxbuf));
            int m = uart_read_bytes(UART_NUM_1, rxbuf, sizeof(rxbuf) - 1, pdMS_TO_TICKS(25));
            LOG_DIRECT("  >>> PHAT HIEN CR95HF UART! TX=GPIO%d RX=GPIO%d | IDN (%dB): ", (int)tx_pin, (int)rx_pin, m);
            for (int i = 0; i < m; i++) LOG_DIRECT("%02X ", rxbuf[i]);
            if (m > 4) {
                char txt[24] = {0};
                int len = rxbuf[1];
                if (len > 15) len = 15;
                for (int i = 0; i < len && (2 + i) < m; i++) {
                    uint8_t c = rxbuf[2 + i];
                    txt[i] = (c >= 32 && c < 127) ? (char)c : '.';
                }
                LOG_DIRECT("| \"%s\"", txt);
            }
            LOG_DIRECT("\r\n");
        }
    }

    uart_driver_delete(UART_NUM_1);
    gpio_reset_pin(tx_pin);
    gpio_reset_pin(rx_pin);
    gpio_set_direction(tx_pin, GPIO_MODE_INPUT);
    gpio_set_direction(rx_pin, GPIO_MODE_INPUT);
    return found;
}

static uint8_t cr95hf_bb_xfer(gpio_num_t sck, gpio_num_t mosi, gpio_num_t miso, uint8_t tx) {
    uint8_t rx = 0;
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(mosi, (tx >> i) & 1);
        delay_us(3);
        gpio_set_level(sck, 1);
        delay_us(3);
        rx = (uint8_t)((rx << 1) | (gpio_get_level(miso) & 1));
        gpio_set_level(sck, 0);
    }
    return rx;
}

static void cr95hf_ss_set(bool ss_is_pi, int ss_pin, int lvl) {
    if (ss_is_pi) {
        pi_drive_pin(ss_pin, lvl);
    } else {
        gpio_set_level((gpio_num_t)ss_pin, lvl);
    }
    delay_us(4);
}

static bool cr95hf_try_spi_combo(gpio_num_t sck, gpio_num_t mosi, gpio_num_t miso,
                                 bool ss_is_pi, int ss_pin, const char *tag) {
    gpio_set_direction(sck, GPIO_MODE_OUTPUT);
    gpio_set_direction(mosi, GPIO_MODE_OUTPUT);
    gpio_set_direction(miso, GPIO_MODE_INPUT);
    gpio_set_pull_mode(miso, GPIO_PULLDOWN_ONLY);
    gpio_set_level(sck, 0);
    gpio_set_level(mosi, 0);
    if (!ss_is_pi) {
        gpio_set_direction((gpio_num_t)ss_pin, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)ss_pin, 1);
    } else {
        pi_drive_pin(ss_pin, 1);
    }
    delay_us(20);

    // 1. Gui lenh ECHO (Control=0x00, Cmd=0x55)
    cr95hf_ss_set(ss_is_pi, ss_pin, 0);
    cr95hf_bb_xfer(sck, mosi, miso, 0x00);
    cr95hf_bb_xfer(sck, mosi, miso, 0x55);
    cr95hf_ss_set(ss_is_pi, ss_pin, 1);

    // 2. Poll trang thai (Control=0x03) cho bit 3 (0x08 = Data Ready)
    uint8_t st = 0;
    bool ready = false;
    for (int t = 0; t < 6; t++) {
        delay_us(600);
        cr95hf_ss_set(ss_is_pi, ss_pin, 0);
        cr95hf_bb_xfer(sck, mosi, miso, 0x03);
        st = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
        cr95hf_ss_set(ss_is_pi, ss_pin, 1);
        if (st != 0x00 && st != 0xFF && (st & 0x08)) {
            ready = true;
            break;
        }
    }

    bool found = false;
    if (ready) {
        // 3. Doc phan hoi (Control=0x02)
        cr95hf_ss_set(ss_is_pi, ss_pin, 0);
        cr95hf_bb_xfer(sck, mosi, miso, 0x02);
        uint8_t resp = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
        cr95hf_ss_set(ss_is_pi, ss_pin, 1);
        if (resp == 0x55) {
            found = true;
            // Doc IDN (0x01, 0x00)
            cr95hf_ss_set(ss_is_pi, ss_pin, 0);
            cr95hf_bb_xfer(sck, mosi, miso, 0x00);
            cr95hf_bb_xfer(sck, mosi, miso, 0x01);
            cr95hf_bb_xfer(sck, mosi, miso, 0x00);
            cr95hf_ss_set(ss_is_pi, ss_pin, 1);

            bool idn_rdy = false;
            for (int t = 0; t < 20; t++) {
                vTaskDelay(pdMS_TO_TICKS(1));
                cr95hf_ss_set(ss_is_pi, ss_pin, 0);
                cr95hf_bb_xfer(sck, mosi, miso, 0x03);
                uint8_t s2 = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
                cr95hf_ss_set(ss_is_pi, ss_pin, 1);
                if (s2 != 0xFF && (s2 & 0x08)) { idn_rdy = true; break; }
            }
            uint8_t idn_buf[24] = {0};
            int idn_len = 0;
            if (idn_rdy) {
                cr95hf_ss_set(ss_is_pi, ss_pin, 0);
                cr95hf_bb_xfer(sck, mosi, miso, 0x02);
                uint8_t code = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
                uint8_t len  = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
                idn_buf[0] = code;
                idn_buf[1] = len;
                int rd = (len < 20) ? len : 20;
                for (int i = 0; i < rd; i++) idn_buf[2 + i] = cr95hf_bb_xfer(sck, mosi, miso, 0x00);
                idn_len = 2 + rd;
                cr95hf_ss_set(ss_is_pi, ss_pin, 1);
            }
            LOG_DIRECT("  >>> PHAT HIEN CR95HF SPI [%s]! SCK=GPIO%d MOSI=GPIO%d MISO=GPIO%d SS=%s (st=0x%02X) | IDN: ",
                       tag, (int)sck, (int)mosi, (int)miso,
                       ss_is_pi ? pi_pin_name(ss_pin) : (ss_pin == 2 ? "GPIO2" : ss_pin == 3 ? "GPIO3" : ss_pin == 4 ? "GPIO4" : "GPIO10"),
                       st);
            for (int i = 0; i < idn_len; i++) LOG_DIRECT("%02X ", idn_buf[i]);
            if (idn_len > 4) {
                char txt[20] = {0};
                int n = idn_buf[1]; if (n > 15) n = 15;
                for (int i = 0; i < n && (2 + i) < idn_len; i++) {
                    uint8_t c = idn_buf[2 + i];
                    txt[i] = (c >= 32 && c < 127) ? (char)c : '.';
                }
                LOG_DIRECT("| \"%s\"", txt);
            }
            LOG_DIRECT("\r\n");
        }
    }

    // Tra chan ve trang thai an toan
    gpio_set_pull_mode(miso, GPIO_FLOATING);
    gpio_set_direction(sck, GPIO_MODE_INPUT);
    gpio_set_direction(mosi, GPIO_MODE_INPUT);
    if (!ss_is_pi) gpio_set_direction((gpio_num_t)ss_pin, GPIO_MODE_INPUT);
    else pi_release_pin(ss_pin);
    return found;
}

static void cr95hf_wake_pulses(bool keep_p1_5_hi) {
    // Gui xung danh thuc IRQ_IN (thap 200us -> cao) tren cac chan keo cao PI4IOE & GPIO trong
    if (keep_p1_5_hi) {
        pi_drive_pin(13, 1); // P1_5 = HIGH (neu la chan cap nguon NFC)
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    const int wake_pi[4] = {4, 8, 9, 12}; // P0_4, P1_0, P1_1, P1_4
    for (int i = 0; i < 4; i++) {
        pi_drive_pin(wake_pi[i], 0);
        delay_us(200);
        pi_drive_pin(wake_pi[i], 1);
        pi_release_pin(wake_pi[i]);
    }
    const gpio_num_t wake_eg[4] = {GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_10};
    for (int i = 0; i < 4; i++) {
        gpio_set_direction(wake_eg[i], GPIO_MODE_OUTPUT);
        gpio_set_level(wake_eg[i], 0);
        delay_us(200);
        gpio_set_level(wake_eg[i], 1);
        gpio_set_direction(wake_eg[i], GPIO_MODE_INPUT);
    }
    vTaskDelay(pdMS_TO_TICKS(15));
}

static void probe_cr95hf_nfc(void) {
    LOG_DIRECT("\r\n================ DO TIM MODULE NFC CR95HFV5 & LIEN KET CHAN ================\r\n");
    s_pi_out0 = 0xFF; s_pi_out1 = 0xFF;
    s_pi_cfg0 = 0xF0; s_pi_cfg1 = 0xFF;
    pi_sync_dirs_outs();

    const gpio_num_t eg[4] = {GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_10};
    const char *eg_name[4] = {"GPIO2", "GPIO3", "GPIO4", "GPIO10"};

    // --- BUOC 1: DO LIEN KET PHAN CUNG GIUA CAC CHAN PI4IOE5V6416 <-> ESP32-C3 ---
    uint8_t b_pu0 = 0, b_pu1 = 0, b_pd0 = 0, b_pd1 = 0, b_epu = 0, b_epd = 0;
    read_all_pupd(&b_pu0, &b_pu1, &b_pd0, &b_pd1, &b_epu, &b_epd, -1);
    LOG_DIRECT("[LINK Base] PI4 P0(PU=%02X PD=%02X) P1(PU=%02X PD=%02X) | ESP(PU=%02X PD=%02X)\r\n",
               b_pu0 & 0xF0, b_pd0 & 0xF0, b_pu1, b_pd1, b_epu, b_epd);

    const int test_pi[] = {4, 8, 9, 12, 13, 5, 6, 7, 11, 14, 15}; // P0_4, P1_0, P1_1, P1_4, P1_5, va 6 chan tha noi
    const int test_lv[] = {0, 0, 0,  0,  1, 0, 0, 0,  0,  0,  0};
    for (int t = 0; t < (int)(sizeof(test_pi) / sizeof(test_pi[0])); t++) {
        int id = test_pi[t];
        int lv = test_lv[t];
        pi_drive_pin(id, lv);
        vTaskDelay(pdMS_TO_TICKS(id == 13 ? 20 : 4));

        // Kiem tra doc lai chinh chan dang keo (phan biet tro keo hay noi thang VCC/GND)
        uint8_t r0 = 0, r1 = 0;
        pi4ioe_read_byte(0x00, &r0);
        pi4ioe_read_byte(0x01, &r1);
        int self_rd = (id < 8) ? ((r0 >> id) & 1) : ((r1 >> (id - 8)) & 1);

        uint8_t pu0 = 0, pu1 = 0, pd0 = 0, pd1 = 0, epu = 0, epd = 0;
        read_all_pupd(&pu0, &pu1, &pd0, &pd1, &epu, &epd, -1);

        int hits = 0;
        for (int b = 4; b < 8; b++) {
            if (b == id) continue;
            if ((((pu0 ^ b_pu0) | (pd0 ^ b_pd0)) & (1 << b))) {
                LOG_DIRECT("  [LINK] Keo %s=%d (rd=%d) -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           pi_pin_name(id), lv, self_rd, pi_pin_name(b),
                           (b_pu0 >> b) & 1, (b_pd0 >> b) & 1, (pu0 >> b) & 1, (pd0 >> b) & 1);
                hits++;
            }
        }
        for (int b = 0; b < 8; b++) {
            if ((b + 8) == id || b == 2) continue;
            if ((((pu1 ^ b_pu1) | (pd1 ^ b_pd1)) & (1 << b))) {
                LOG_DIRECT("  [LINK] Keo %s=%d (rd=%d) -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           pi_pin_name(id), lv, self_rd, pi_pin_name(b + 8),
                           (b_pu1 >> b) & 1, (b_pd1 >> b) & 1, (pu1 >> b) & 1, (pd1 >> b) & 1);
                hits++;
            }
        }
        for (int i = 0; i < 4; i++) {
            if ((((epu ^ b_epu) | (epd ^ b_epd)) & (1 << i))) {
                LOG_DIRECT("  [LINK] Keo %s=%d (rd=%d) -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           pi_pin_name(id), lv, self_rd, eg_name[i],
                           (b_epu >> i) & 1, (b_epd >> i) & 1, (epu >> i) & 1, (epd >> i) & 1);
                hits++;
            }
        }
        if (self_rd != lv) {
            LOG_DIRECT("  [PIN HARD] %s keo %d nhung doc lai van=%d (co the noi cung VCC/GND)\r\n",
                       pi_pin_name(id), lv, self_rd);
        }
        if (id == 13 && hits > 0) {
            scan_i2c_extra_devices("P1_5_HI");
        }
        pi_release_pin(id);
    }

    // Kiem tra keo tung chan ESP32 GPIO 2,3,4,10 xuong 0 xem co lam thay doi PI4IOE / GPIO khac khong
    for (int s = 0; s < 4; s++) {
        gpio_set_direction(eg[s], GPIO_MODE_OUTPUT);
        gpio_set_level(eg[s], 0);
        vTaskDelay(pdMS_TO_TICKS(4));
        uint8_t pu0 = 0, pu1 = 0, pd0 = 0, pd1 = 0, epu = 0, epd = 0;
        read_all_pupd(&pu0, &pu1, &pd0, &pd1, &epu, &epd, s);
        for (int b = 4; b < 8; b++) {
            if ((((pu0 ^ b_pu0) | (pd0 ^ b_pd0)) & (1 << b))) {
                LOG_DIRECT("  [LINK] Keo %s=0 -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           eg_name[s], pi_pin_name(b),
                           (b_pu0 >> b) & 1, (b_pd0 >> b) & 1, (pu0 >> b) & 1, (pd0 >> b) & 1);
            }
        }
        for (int b = 0; b < 8; b++) {
            if (b == 2) continue;
            if ((((pu1 ^ b_pu1) | (pd1 ^ b_pd1)) & (1 << b))) {
                LOG_DIRECT("  [LINK] Keo %s=0 -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           eg_name[s], pi_pin_name(b + 8),
                           (b_pu1 >> b) & 1, (b_pd1 >> b) & 1, (pu1 >> b) & 1, (pd1 >> b) & 1);
            }
        }
        for (int i = 0; i < 4; i++) {
            if (i == s) continue;
            if ((((epu ^ b_epu) | (epd ^ b_epd)) & (1 << i))) {
                LOG_DIRECT("  [LINK] Keo %s=0 -> %s doi (PU,PD): (%d,%d)->(%d,%d)\r\n",
                           eg_name[s], eg_name[i],
                           (b_epu >> i) & 1, (b_epd >> i) & 1, (epu >> i) & 1, (epd >> i) & 1);
            }
        }
        gpio_set_direction(eg[s], GPIO_MODE_INPUT);
    }

    // --- BUOC 2: QUET CR95HF UART 57600 TREN 12 CAP (TX, RX) CUA GPIO 2,3,4,10 ---
    bool nfc_found = false;
    LOG_DIRECT("[CR95HF] Quet UART 57600 tren cac cap GPIO 2, 3, 4, 10...\r\n");
    for (int pass = 0; pass < 2 && !nfc_found; pass++) {
        cr95hf_wake_pulses(pass == 1);
        const char *ptag = (pass == 0) ? "DEF" : "P1_5_HI";
        for (int tx = 0; tx < 4 && !nfc_found; tx++) {
            for (int rx = 0; rx < 4 && !nfc_found; rx++) {
                if (tx == rx) continue;
                if (cr95hf_try_uart_pair(eg[tx], eg[rx], ptag)) nfc_found = true;
            }
        }
        if (pass == 1) pi_release_pin(13);
    }

    // --- BUOC 3: QUET CR95HF SPI (ECHO 0x55 + IDN) ---
    if (!nfc_found) {
        LOG_DIRECT("[CR95HF] Quet SPI (GPIO 2,3,4,10 + SS tren PI4IOE + dung chung CLK/DIO)...\r\n");
        for (int pass = 0; pass < 2 && !nfc_found; pass++) {
            cr95hf_wake_pulses(pass == 1);
            const char *ptag = (pass == 0) ? "DEF" : "P1_5_HI";

            // 3A: Ca 4 chan SPI tren ESP32-C3 (GPIO 2, 3, 4, 10)
            for (int a = 0; a < 4 && !nfc_found; a++) {
                for (int b = 0; b < 4 && !nfc_found; b++) {
                    if (b == a) continue;
                    for (int c = 0; c < 4 && !nfc_found; c++) {
                        if (c == a || c == b) continue;
                        int d = 6 - a - b - c;
                        if (cr95hf_try_spi_combo(eg[a], eg[b], eg[c], false, (int)eg[d], ptag)) nfc_found = true;
                    }
                }
            }

            // 3B: SCK/MOSI/MISO tren GPIO 2,3,4,10 + SS tren PI4IOE (P0_4, P1_0, P1_1, P1_4)
            const int ss_pi[4] = {4, 8, 9, 12};
            for (int si = 0; si < 4 && !nfc_found; si++) {
                vTaskDelay(1);
                for (int a = 0; a < 4 && !nfc_found; a++) {
                    for (int b = 0; b < 4 && !nfc_found; b++) {
                        if (b == a) continue;
                        for (int c = 0; c < 4 && !nfc_found; c++) {
                            if (c == a || c == b) continue;
                            if (cr95hf_try_spi_combo(eg[a], eg[b], eg[c], true, ss_pi[si], ptag)) nfc_found = true;
                        }
                    }
                }
            }

            // 3C: Dung chung CLK(GPIO1)/DIO(GPIO0) voi LED + MISO tren GPIO 2,3,4,10 + SS tren PI4IOE
            for (int si = 0; si < 4 && !nfc_found; si++) {
                for (int m = 0; m < 4 && !nfc_found; m++) {
                    if (cr95hf_try_spi_combo(GPIO_NUM_1, GPIO_NUM_0, eg[m], true, ss_pi[si], "LED_BUS")) nfc_found = true;
                    if (!nfc_found && cr95hf_try_spi_combo(GPIO_NUM_0, GPIO_NUM_1, eg[m], true, ss_pi[si], "LED_SWAP")) nfc_found = true;
                }
            }
            if (pass == 1) pi_release_pin(13);
        }
    }

    if (!nfc_found) {
        LOG_DIRECT("[CR95HF] Chua thay phan hoi ECHO 0x55 tu UART/SPI tren cac to hop tren.\r\n");
    }

    // Khoi phuc lai chan LED (GPIO 0, GPIO 1) va PI4IOE5V6416 an toan
    gpio_set_direction(PIN_CLK, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_DIO, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_CLK, 0);
    gpio_set_level(PIN_DIO, 0);
    s_pi_cfg0 = 0xF0; s_pi_cfg1 = 0xFF;
    pi_sync_dirs_outs();
    i2c_write_byte(0x48, 0x00);
    i2c_write_byte(0x49, 0x00);
    i2c_write_byte(0x46, 0xE0);
    i2c_write_byte(0x47, 0xC8);
    LOG_DIRECT("============================================================================\r\n\r\n");
}

// ============================================================================
// BỘ ĐIỀU KHIỂN ÂM THANH ES8388 & I2S MASTER
// ============================================================================
static bool init_i2s(void) {
    LOG_DIRECT("[I2S] Dang khoi tao I2S Master (MCLK=%d, BCLK=%d, DOUT=%d, WS=%d, Rate=%dHz)...\r\n",
               s_mclk_pin, PIN_I2S_BCLK, PIN_I2S_DOUT, PIN_I2S_WS, I2S_SAMPLE_RATE);

    gpio_reset_pin(s_mclk_pin);
    gpio_reset_pin(PIN_I2S_BCLK);
    gpio_reset_pin(PIN_I2S_DOUT);
    gpio_reset_pin(PIN_I2S_WS);

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 256;
    chan_cfg.auto_clear = true;
    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_tx_handle, NULL);
    if (ret != ESP_OK) {
        LOG_DIRECT("[I2S] Loi tao channel: %s\r\n", esp_err_to_name(ret));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(I2S_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = s_mclk_pin,
            .bclk = PIN_I2S_BCLK,
            .ws   = PIN_I2S_WS,
            .dout = PIN_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(s_tx_handle, &std_cfg);
    if (ret != ESP_OK) {
        LOG_DIRECT("[I2S] Loi init std mode: %s\r\n", esp_err_to_name(ret));
        return false;
    }

    int16_t zeros[256] = {0};
    size_t preloaded = sizeof(zeros);
    int preload_cnt = 0;
    while (preloaded == sizeof(zeros) && preload_cnt < 24) {
        if (i2s_channel_preload_data(s_tx_handle, zeros, sizeof(zeros), &preloaded) != ESP_OK) break;
        preload_cnt++;
    }
    LOG_DIRECT("[I2S] Preload DMA xong (%d chunks)\r\n", preload_cnt);

    ret = i2s_channel_enable(s_tx_handle);
    if (ret != ESP_OK) {
        LOG_DIRECT("[I2S] Loi enable channel: %s\r\n", esp_err_to_name(ret));
        return false;
    }

    // Bom du lieu im lang bang timeout_ms=1000ms (IDF v5.1 tinh bang ms, khong phai ticks)
    size_t written = 0;
    bool warmup_ok = true;
    for (int i = 0; i < 8; i++) {
        esp_err_t wret = i2s_channel_write(s_tx_handle, zeros, sizeof(zeros), &written, 1000);
        if (wret != ESP_OK) {
            LOG_DIRECT("[I2S] LOI warmup write #%d: %s (written=%u)\r\n",
                       i, esp_err_to_name(wret), (unsigned)written);
            warmup_ok = false;
            break;
        }
    }

    LOG_DIRECT("[I2S] Warmup write: %s | I2S Driver san sang!\r\n", warmup_ok ? "OK" : "FAILED");
    return warmup_ok;
}

static bool init_es8388(void) {
    if (!s_es8388_ready) {
        if (probe_i2c_addr(0x10)) {
            s_es8388_addr = 0x10;
            s_es8388_ready = true;
        } else if (probe_i2c_addr(0x11)) {
            s_es8388_addr = 0x11;
            s_es8388_ready = true;
        }
    }

    if (!s_es8388_ready) {
        LOG_DIRECT("[ES8388] CHUA PHAT HIEN ES8388 TAI 0x10 / 0x11 (Kiem tra nguon/han I2C)!\r\n");
        return false;
    }

    LOG_DIRECT("[ES8388] Khoi tao chip DAC tai dia chi 0x%02X (EnRef=1, Ibias ON, DLL off)...\r\n", s_es8388_addr);

    // 1. Mute (kem SoftRamp) & tat dau ra, giu DEM/STM o trang thai reset trong luc cau hinh
    es8388_write_reg(0x19, 0x24); // DACCONTROL3: DACSoftRamp=1, DACMute=1
    es8388_write_reg(0x04, 0xC0); // DACPOWER: Power down DAC L/R & tat LOUT1/ROUT1/LOUT2/ROUT2
    es8388_write_reg(0x02, 0xF3); // CHIPPOWER: Reset/stop ADC & DAC state machines

    // 2. Bat EnRef=1 & Ibias day du (PdnIbiasgen=0), nap nhanh tu VMID qua 50kOhm
    es8388_write_reg(0x00, 0x05); // CONTROL1: EnRef=1 (0x04), VMIDSEL=01 (50k fast charge)
    es8388_write_reg(0x01, 0x00); // CONTROL2: Normal VrefBuf, PdnAna=0, PdnIbiasgen=0, PdnVrefbuf=0
    es8388_write_reg(0x07, 0x7C); // ANAVOLMANAG: Default

    // 3. Tat DLL noi (khuyen nghi Espressif khi MCLK tu PLL chia le tren chip khong co APLL)
    es8388_write_reg(0x35, 0xA0);
    es8388_write_reg(0x37, 0xD0);
    es8388_write_reg(0x39, 0xD0);

    // 4. Cau hinh I2S Slave 16-bit Philips, 256*Fs dong bo cho ca ADC & DAC (do dung slrck=1)
    es8388_write_reg(0x08, 0x00); // MASTERMODE: Slave mode
    es8388_write_reg(0x0C, 0x0C); // ADCCONTROL4: 16-bit Philips I2S
    es8388_write_reg(0x0D, 0x02); // ADCCONTROL5: Single Speed 256*Fs
    es8388_write_reg(0x10, 0xC0); // ADCCONTROL8: Mute Left ADC (-96dB)
    es8388_write_reg(0x11, 0xC0); // ADCCONTROL9: Mute Right ADC (-96dB)
    es8388_write_reg(0x03, 0xFF); // ADCPOWER: Tat khoi analog ADC/MicBias de tiet kiem dong tren 3.2V
    es8388_write_reg(0x17, 0x18); // DACCONTROL1: 16-bit Philips I2S
    es8388_write_reg(0x18, 0x02); // DACCONTROL2: Single Speed 256*Fs
    es8388_write_reg(0x1C, 0x08); // DACCONTROL6: Deemph=OFF, ClickFree=1
    es8388_write_reg(0x1D, 0x00); // DACCONTROL7: Normal stereo scale
    es8388_write_reg(0x2B, 0x80); // DACCONTROL21: slrck=1 (dung chung LRCK)
    es8388_write_reg(0x2D, 0x00); // DACCONTROL23: VROI=0 (1.5k), ROUT2INV=0

    // 5. Cau hinh Output Mixer: chi lay DAC L->L va R->R, khoa tat ca duong xuyen kenh/bypass
    es8388_write_reg(0x26, 0x00); // DACCONTROL16
    es8388_write_reg(0x27, 0x90); // DACCONTROL17: LD2LO=1, LI2LO=0
    es8388_write_reg(0x28, 0x38); // DACCONTROL18: RD2LO=0, RI2LO=0
    es8388_write_reg(0x29, 0x38); // DACCONTROL19: LD2RO=0, LI2RO=0
    es8388_write_reg(0x2A, 0x90); // DACCONTROL20: RD2RO=1, RI2RO=0

    // 6. Co dinh Digital 0dB & Analog Output -6dB (0x1A = Muc 2 da chot sach tieng tren PAM8403 5V)
    es8388_write_reg(0x1A, 0x00); // LDACVOL = 0dB
    es8388_write_reg(0x1B, 0x00); // RDACVOL = 0dB
    es8388_write_reg(0x2E, 0x1A); // LOUT1VOL = -6dB (Muc 2)
    es8388_write_reg(0x2F, 0x1A); // ROUT1VOL = -6dB (Muc 2)
    es8388_write_reg(0x30, 0x1A); // LOUT2VOL = -6dB (Muc 2)
    es8388_write_reg(0x31, 0x1A); // ROUT2VOL = -6dB (Muc 2)

    // 7. Khoi dong State Machine, cho tu VMID on dinh 180ms roi moi mo DAC/OUT & Soft-Unmute
    es8388_write_reg(0x02, 0x00); // Power UP DAC Vref, DLL/clock & State Machine
    vTaskDelay(pdMS_TO_TICKS(180));
    es8388_write_reg(0x00, 0x15); // SameFs=1 (0x10) | EnRef=1 (0x04) | VMIDSEL=50k (0x01)
    es8388_write_reg(0x04, 0x3C); // DAC L/R ON + OUT1/OUT2 ON
    vTaskDelay(pdMS_TO_TICKS(20));
    es8388_write_reg(0x19, 0x20); // Unmute DAC voi DACSoftRamp=1 (DACMute bit2 = 0)

    // 8. Doc nguoc thanh ghi de xac minh ES8388
    uint8_t r00 = 0, r01 = 0, r02 = 0, r04 = 0, r17 = 0, r18 = 0, r19 = 0, r27 = 0, r2b = 0, r2e = 0, r30 = 0, r35 = 0;
    es8388_read_reg(0x00, &r00);
    es8388_read_reg(0x01, &r01);
    es8388_read_reg(0x02, &r02);
    es8388_read_reg(0x04, &r04);
    es8388_read_reg(0x17, &r17);
    es8388_read_reg(0x18, &r18);
    es8388_read_reg(0x19, &r19);
    es8388_read_reg(0x27, &r27);
    es8388_read_reg(0x2B, &r2b);
    es8388_read_reg(0x2E, &r2e);
    es8388_read_reg(0x30, &r30);
    es8388_read_reg(0x35, &r35);
    LOG_DIRECT("[ES8388] Doc lai: R00=0x%02X R01=0x%02X R02=0x%02X R04=0x%02X R17=0x%02X R18=0x%02X R19=0x%02X R27=0x%02X R2B=0x%02X OUT1=0x%02X OUT2=0x%02X R35=0x%02X\r\n",
               r00, r01, r02, r04, r17, r18, r19, r27, r2b, r2e, r30, r35);

    if (r04 != 0x3C || r17 != 0x18) {
        LOG_DIRECT("[ES8388] LOI: Thanh ghi khong khop (I2C sai dia chi 0x%02X?), se thu lai!\r\n", s_es8388_addr);
        s_es8388_ready = false;
        s_es8388_inited = false;
        return false;
    }

    s_es8388_inited = true;
    LOG_DIRECT("[ES8388] Khoi tao thanh cong!\r\n");
    return true;
}

static void check_es8388_health(const char *tag) {
    if (!s_es8388_ready) return;
    uint8_t r00 = 0, r01 = 0, r02 = 0, r04 = 0, r19 = 0;
    esp_err_t e0 = es8388_read_reg(0x00, &r00);
    esp_err_t e1 = es8388_read_reg(0x04, &r04);
    es8388_read_reg(0x01, &r01);
    es8388_read_reg(0x02, &r02);
    es8388_read_reg(0x19, &r19);
    if (e0 != ESP_OK || e1 != ESP_OK) {
        LOG_DIRECT("[ES8388 Health @%s] Loi doc I2C!\r\n", tag);
        return;
    }
    LOG_DIRECT("[ES8388 Health @%s] R00=0x%02X R01=0x%02X R02=0x%02X R04=0x%02X R19=0x%02X\r\n",
               tag, r00, r01, r02, r04, r19);
    if (r04 != 0x3C || (r00 & 0x04) == 0 || (r19 & 0x04) != 0) {
        LOG_DIRECT("[ES8388] CANH BAO: Chip bi reset/sut ap! Dang khoi tao lai...\r\n");
        init_es8388();
    }
}

static inline void es8388_set_out_vol(uint8_t out_reg) {
    if (!s_es8388_ready) return;
    es8388_write_reg(0x2E, out_reg);
    es8388_write_reg(0x2F, out_reg);
    es8388_write_reg(0x30, out_reg);
    es8388_write_reg(0x31, out_reg);
    uint8_t rb = 0;
    es8388_read_reg(0x2E, &rb);
    LOG_DIRECT("[ES8388] Set OUT1/OUT2 = 0x%02X (readback=0x%02X)\r\n", out_reg, rb);
}



// ============================================================================
// HỆ THỐNG ÂM THANH RETRO CHIPTUNE TỔNG HỢP
// ============================================================================
typedef enum {
    SOUND_NONE = 0,
    SOUND_STARTUP,
    SOUND_DIGIT,
    SOUND_HEARTBEAT,
    SOUND_SMILEY,
    SOUND_PACMAN,
    SOUND_THUNDER,
    SOUND_EQUALIZER,
    SOUND_FIRE,
} sound_effect_t;

static QueueHandle_t s_sound_queue = NULL;
static volatile bool s_abort_sfx = false;

static inline void trigger_sound(sound_effect_t sfx) {
    if (s_sound_queue) {
        s_abort_sfx = true;
        xQueueOverwrite(s_sound_queue, &sfx); // Queue length MUST be 1 for xQueueOverwrite!
    }
}

static void play_silence(uint16_t duration_ms) {
    if (!s_tx_handle || duration_ms == 0) {
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
        return;
    }
    int total_samples = (I2S_SAMPLE_RATE * duration_ms) / 1000;
    int16_t zeros[128 * 2] = {0};
    int samples_left = total_samples;
    while (samples_left > 0 && !s_abort_sfx) {
        int chunk = (samples_left > 128) ? 128 : samples_left;
        size_t written = 0;
        if (i2s_channel_write(s_tx_handle, zeros, chunk * sizeof(int16_t) * 2, &written, 1000) != ESP_OK) {
            break;
        }
        samples_left -= chunk;
    }
}

static inline int16_t sine_lookup_interp(uint32_t phase32) {
    uint8_t idx = (uint8_t)(phase32 >> 24);
    uint8_t frac = (uint8_t)((phase32 >> 16) & 0xFF);
    int32_t s0 = SINE_TABLE[idx];
    int32_t s1 = SINE_TABLE[(uint8_t)(idx + 1)];
    return (int16_t)(s0 + (((s1 - s0) * frac) >> 8));
}

// Am sac nhac cu chuan hoa dinh: f + 0.18*cos(2f) + 0.30*sin(3f)
// Dinh tuyet doi = 0.959 (< 1.0, khong bao gio vuot 32767), RMS cao hon sin thuan +0.87dB
// va dua nang luong vao vung 1.5-3kHz giup loa nho nghe to, ro not ma khong tang dien ap dinh vao PAM8403.
static inline int16_t timbre_lookup(uint32_t phase32) {
    int32_t s1 = sine_lookup_interp(phase32);
    int32_t s2 = sine_lookup_interp((phase32 << 1) + 0x40000000U); // cos(2*wt)
    int32_t s3 = sine_lookup_interp(phase32 * 3U);                 // sin(3*wt)
    return (int16_t)((s1 * 256 + s2 * 46 + s3 * 77) >> 8);
}

static void play_note_ex(uint16_t freq, uint16_t duration_ms, int16_t volume, bool rich_timbre) {
    if (!s_tx_handle || freq == 0 || duration_ms == 0) {
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
        return;
    }
    int total_samples = (I2S_SAMPLE_RATE * duration_ms) / 1000;
    if (total_samples < 8) total_samples = 8;
    int16_t buf[128 * 2];
    uint32_t phase = 0;
    uint32_t phase_step = (uint32_t)(((uint64_t)freq << 32) / I2S_SAMPLE_RATE);

    if (volume > 13500) volume = 13500;
    int32_t safe_vol = (int32_t)volume;
    int attack_len = I2S_SAMPLE_RATE / 100; // ~10ms fade-in
    int decay_len  = I2S_SAMPLE_RATE / 55;  // ~18ms fade-out
    if (attack_len > total_samples / 6) attack_len = total_samples / 6;
    if (decay_len > total_samples / 3)  decay_len  = total_samples / 3;

    int samples_left = total_samples;
    bool aborted = false;
    while (samples_left > 0 && !aborted) {
        int chunk = (samples_left > 128) ? 128 : samples_left;
        bool abort_now = s_abort_sfx;
        for (int i = 0; i < chunk; i++) {
            int current_sample = total_samples - samples_left + i;
            int rem = samples_left - i - 1;
            int32_t current_vol = safe_vol;
            if (attack_len > 0 && current_sample < attack_len) {
                current_vol = (safe_vol * current_sample) / attack_len;
            } else if (decay_len > 0 && rem < decay_len) {
                current_vol = (safe_vol * rem) / decay_len;
            }
            if (abort_now) {
                current_vol = (current_vol * (chunk - 1 - i)) / chunk;
            }

            int16_t wave = rich_timbre ? timbre_lookup(phase) : sine_lookup_interp(phase);
            int16_t sample_val = (int16_t)(((int32_t)wave * current_vol) >> 15);
            buf[i * 2]     = sample_val;
            buf[i * 2 + 1] = sample_val;
            phase += phase_step;
        }
        size_t written = 0;
        esp_err_t werr = i2s_channel_write(s_tx_handle, buf, chunk * sizeof(int16_t) * 2, &written, 1000);
        if (werr != ESP_OK) {
            LOG_DIRECT("[AUDIO] Loi I2S write: %s\r\n", esp_err_to_name(werr));
            break;
        }
        samples_left -= chunk;
        if (abort_now) aborted = true;
    }
}

static inline void play_tone(uint16_t freq, uint16_t duration_ms, int16_t volume) {
    play_note_ex(freq, duration_ms, volume, true);
}

static void play_sweep(uint16_t f_start, uint16_t f_end, uint16_t duration_ms, int16_t volume) {
    if (!s_tx_handle || duration_ms == 0) {
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
        return;
    }
    int total_samples = (I2S_SAMPLE_RATE * duration_ms) / 1000;
    if (total_samples < 16) total_samples = 16;
    int16_t buf[128 * 2];
    uint32_t phase = 0;

    if (volume > 13500) volume = 13500;
    int32_t safe_vol = (int32_t)volume;
    int attack_len = I2S_SAMPLE_RATE / 125; // ~8ms
    int decay_len  = I2S_SAMPLE_RATE / 83;  // ~12ms
    if (attack_len > total_samples / 6) attack_len = total_samples / 6;
    if (decay_len > total_samples / 3)  decay_len  = total_samples / 3;

    int samples_left = total_samples;
    bool aborted = false;
    while (samples_left > 0 && !aborted) {
        int chunk = (samples_left > 128) ? 128 : samples_left;
        bool abort_now = s_abort_sfx;
        for (int i = 0; i < chunk; i++) {
            int pos = total_samples - samples_left + i;
            int rem = samples_left - i - 1;
            int32_t current_vol = safe_vol;
            if (attack_len > 0 && pos < attack_len) {
                current_vol = (safe_vol * pos) / attack_len;
            } else if (decay_len > 0 && rem < decay_len) {
                current_vol = (safe_vol * rem) / decay_len;
            }
            if (abort_now) {
                current_vol = (current_vol * (chunk - 1 - i)) / chunk;
            }

            int32_t freq = (int32_t)f_start + (((int32_t)f_end - (int32_t)f_start) * pos) / total_samples;
            if (freq < 20) freq = 20;
            uint32_t step = (uint32_t)(((uint64_t)(uint32_t)freq << 32) / I2S_SAMPLE_RATE);
            int16_t sample_val = (int16_t)(((int32_t)sine_lookup_interp(phase) * current_vol) >> 15);
            buf[i * 2]     = sample_val;
            buf[i * 2 + 1] = sample_val;
            phase += step;
        }
        size_t written = 0;
        esp_err_t werr = i2s_channel_write(s_tx_handle, buf, chunk * sizeof(int16_t) * 2, &written, 1000);
        if (werr != ESP_OK) {
            LOG_DIRECT("[AUDIO] Loi I2S write (sweep): %s\r\n", esp_err_to_name(werr));
            break;
        }
        samples_left -= chunk;
        if (abort_now) aborted = true;
    }
}

static void play_startup_jingle(void) {
    // Arpeggio sach: Do-Mi-Sol-Do (C5-E5-G5-C6)
    const uint16_t notes[] = {523, 659, 784, 1046};
    const uint16_t durs[]  = {200, 180, 180, 350};
    for (int i = 0; i < 4 && !s_abort_sfx; i++) {
        play_tone(notes[i], durs[i], 9500);
        play_silence(50);
    }
}

static void play_digit_ding(void) {
    static const uint16_t pentatonic[] = {523, 587, 659, 784, 880, 1046};
    static uint8_t idx = 0;
    play_tone(pentatonic[idx % 6], 80, 9500);
    idx++;
}

static void play_heartbeat_sfx(void) {
    // Giu bien do <= 9500 de tranh clip PAM8403 tren nguon 3.2V
    play_note_ex(150, 90, 9500, false);
    play_silence(60);
    if (!s_abort_sfx) {
        play_note_ex(110, 110, 9000, false);
    }
}

static void play_smiley_sfx(void) {
    play_sweep(580, 1220, 160, 9500);
}

static void play_pacman_sfx(void) {
    play_sweep(380, 760, 80, 9000);
    if (!s_abort_sfx) {
        play_sweep(760, 380, 80, 9000);
    }
}

static void play_thunder_sfx(void) {
    play_sweep(190, 65, 260, 9500);
}

static void play_equalizer_melody(void) {
    // Giai dieu not nhac sach: Ode to Joy
    const uint16_t notes[] = {659, 659, 698, 784, 784, 698, 659, 587, 523, 523, 587, 659, 659, 587, 587};
    const uint16_t durs[]  = {240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 340, 140, 440};
    for (int i = 0; i < 15 && !s_abort_sfx; i++) {
        play_tone(notes[i], durs[i], 9500);
        play_silence(40);
    }
}

static void play_fire_crackles(void) {
    const uint16_t pops[][2] = {{420, 180}, {580, 220}, {480, 160}};
    for (int i = 0; i < 3 && !s_abort_sfx; i++) {
        play_sweep(pops[i][0], pops[i][1], 28, 5500);
        play_silence(95);
    }
}

#define VOICE_VOL_Q10 631 // 30000 * 631 / 1024 = 18486 (khop Muc 2: OUT=0x1A -6dB)

static void play_voice_clip(int clip_idx, int32_t vol_q10 = VOICE_VOL_Q10) {
    if (!s_tx_handle || clip_idx < 0 || clip_idx >= VOICE_CLIP_COUNT) return;
    const uint8_t *src = &VOICE_BANK_ULAW[VOICE_CLIPS[clip_idx].offset];
    uint32_t total_samples = VOICE_CLIPS[clip_idx].num_samples;
    if (total_samples == 0) return;

    int16_t prev_s = 0;
    bool have_prev = false;

    int16_t buf[128 * 2];
    int out_frames = 0;

    for (uint32_t s = 0; s < total_samples; s++) {
        // Giai ma truc tiep G.711 u-law 8-bit -> 16-bit PCM (khong du doan/step_index -> 0% gai "kit")
        int32_t raw = ULAW_TO_PCM[src[s]];
        int32_t scaled = (raw * vol_q10) >> 10;
        if (scaled > 32767) scaled = 32767;
        else if (scaled < -32768) scaled = -32768;
        int16_t cur_s = (int16_t)scaled;

        if (!have_prev) {
            prev_s = cur_s;
            have_prev = true;
            continue;
        }

        // Noi suy tuyen tinh 2x (24kHz -> 48kHz)
        int16_t mid = (int16_t)(((int32_t)prev_s + (int32_t)cur_s) >> 1);
        buf[out_frames * 2]     = prev_s;
        buf[out_frames * 2 + 1] = prev_s;
        out_frames++;
        buf[out_frames * 2]     = mid;
        buf[out_frames * 2 + 1] = mid;
        out_frames++;
        prev_s = cur_s;

        if (out_frames >= 128) {
            size_t written = 0;
            esp_err_t werr = i2s_channel_write(s_tx_handle, buf, out_frames * sizeof(int16_t) * 2, &written, 1000);
            if (werr != ESP_OK) {
                LOG_DIRECT("[AUDIO] Loi I2S write (voice #%d): %s\r\n", clip_idx, esp_err_to_name(werr));
                return;
            }
            out_frames = 0;
        }
    }

    if (have_prev) {
        if (out_frames + 2 > 128) {
            size_t written = 0;
            i2s_channel_write(s_tx_handle, buf, out_frames * sizeof(int16_t) * 2, &written, 1000);
            out_frames = 0;
        }
        int16_t tail = (int16_t)((int32_t)prev_s >> 1);
        buf[out_frames * 2]     = prev_s;
        buf[out_frames * 2 + 1] = prev_s;
        out_frames++;
        buf[out_frames * 2]     = tail;
        buf[out_frames * 2 + 1] = tail;
        out_frames++;
    }
    if (out_frames > 0) {
        size_t written = 0;
        i2s_channel_write(s_tx_handle, buf, out_frames * sizeof(int16_t) * 2, &written, 1000);
    }
    play_silence(50);
}

static inline void play_char_voice(char c) {
    if (c >= '0' && c <= '9')      play_voice_clip(c - '0');
    else if (c >= 'A' && c <= 'Z') play_voice_clip(c - 'A' + 10);
    else if (c >= 'a' && c <= 'z') play_voice_clip(c - 'a' + 10);
}

static void audio_task(void *pvParameters) {
    sound_effect_t sfx;
    while (1) {
        if (xQueueReceive(s_sound_queue, &sfx, portMAX_DELAY) == pdTRUE) {
            s_abort_sfx = false;
            switch (sfx) {
                case SOUND_STARTUP:   play_startup_jingle();   break;
                case SOUND_DIGIT:     play_digit_ding();       break;
                case SOUND_HEARTBEAT: play_heartbeat_sfx();    break;
                case SOUND_SMILEY:    play_smiley_sfx();       break;
                case SOUND_PACMAN:    play_pacman_sfx();       break;
                case SOUND_THUNDER:   play_thunder_sfx();      break;
                case SOUND_EQUALIZER: play_equalizer_melody(); break;
                case SOUND_FIRE:      play_fire_crackles();    break;
                default: break;
            }
            if (!s_abort_sfx) {
                play_silence(8);
            }
        }
    }
}

// ============================================================================
// HỆ THỐNG ĐỒ HỌA MA TRẬN 16x16 FULL RGB
// ============================================================================
static void draw_pixel(int x, int y, bool r, bool g, bool b) {
    if (x < 0 || x >= 16 || y < 0 || y >= 16) return;

    uint8_t ic = x / 4;
    uint8_t col = x % 4;
    uint8_t row = 15 - y;

    uint8_t t = row % 8;
    uint8_t addr_R = t * 3 + 0;
    uint8_t addr_G = t * 3 + 1;
    uint8_t addr_B = t * 3 + 2;

    uint8_t com_bit = (row >= 8) ? ((3 - col) * 2) : ((3 - col) * 2 + 1);
    uint8_t mask = (1 << com_bit);

    if (r) fb[ic][addr_R] |= mask; else fb[ic][addr_R] &= ~mask;
    if (g) fb[ic][addr_G] |= mask; else fb[ic][addr_G] &= ~mask;
    if (b) fb[ic][addr_B] |= mask; else fb[ic][addr_B] &= ~mask;
}

static void draw_bitmap(const uint16_t bmp[16], bool r, bool g, bool b) {
    for (int y = 0; y < 16; y++) {
        uint16_t bits = bmp[y];
        for (int x = 0; x < 16; x++) {
            if (bits & (1 << (15 - x))) {
                draw_pixel(x, y, r, g, b);
            }
        }
    }
}

static void draw_char(char c, bool r, bool g, bool b) {
    int idx = -1;
    if (c >= '0' && c <= '9') idx = c - '0';
    else if (c >= 'A' && c <= 'Z') idx = c - 'A' + 10;
    else if (c >= 'a' && c <= 'z') idx = c - 'a' + 10;

    if (idx >= 0 && idx < 36) {
        draw_bitmap(FONT_16X16[idx], r, g, b);
    }
}

#if !AUDIO_NOTE_TEST_ONLY
// 1. TEST MÀU TOÀN MÀN HÌNH
static void test_full_colors(void) {
    LOG_DIRECT(">>> 1. TEST TOAN MAN HINH: RED -> GREEN -> BLUE -> WHITE <<<\r\n");

    fb_clear();
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) draw_pixel(x, y, true, false, false);
    fb_render(); vTaskDelay(pdMS_TO_TICKS(1000));

    fb_clear();
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) draw_pixel(x, y, false, true, false);
    trigger_sound(SOUND_DIGIT);
    fb_render(); vTaskDelay(pdMS_TO_TICKS(1000));

    fb_clear();
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) draw_pixel(x, y, false, false, true);
    trigger_sound(SOUND_SMILEY);
    fb_render(); vTaskDelay(pdMS_TO_TICKS(1000));

    fb_clear();
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) draw_pixel(x, y, true, true, true);
    trigger_sound(SOUND_STARTUP);
    fb_render(); vTaskDelay(pdMS_TO_TICKS(1000));
}

// 2. CHẠY CHỮ SỐ 0 -> 9 (KÈM ÂM THANH DING)
static void test_digits_0_to_9(void) {
    LOG_DIRECT(">>> 2. TEST CHU SO 0 -> 9 (Kem am thanh Ding) <<<\r\n");
    bool colors[10][3] = {
        {true, false, false}, // 0: Đỏ
        {false, true, false}, // 1: Xanh lá
        {false, false, true}, // 2: Xanh dương
        {true, true, false},  // 3: Vàng
        {false, true, true},  // 4: Xanh ngọc Cyan
        {true, false, true},  // 5: Hồng Magenta
        {true, true, true},   // 6: Trắng
        {true, true, false},  // 7: Vàng
        {false, true, true},  // 8: Xanh ngọc
        {true, false, true}   // 9: Hồng
    };

    for (int d = 0; d <= 9; d++) {
        fb_clear();
        draw_char('0' + d, colors[d][0], colors[d][1], colors[d][2]);
        trigger_sound(SOUND_DIGIT);
        fb_render();
        vTaskDelay(pdMS_TO_TICKS(650));
    }
}

// 3. CHẠY TỪ KHÓA CHỮ CÁI: E-S-P-3-2  O-K
static void test_words_esp_ok(void) {
    LOG_DIRECT(">>> 3. TEST CHU CAI: E-S-P-3-2  O-K <<<\r\n");
    const char text[] = "ESP32OK";
    for (int i = 0; text[i] != '\0'; i++) {
        fb_clear();
        draw_char(text[i], true, true, false);
        trigger_sound(SOUND_DIGIT);
        fb_render();
        vTaskDelay(pdMS_TO_TICKS(700));
    }
}

// 4. BỘ 6 HOẠT HÌNH PIXEL ART
static const uint16_t HEART_BIG[16] = {
    0x0000, 0x0E70, 0x3FFC, 0x7FFE, 0x7FFE, 0x7FFE, 0x3FFC, 0x3FFC,
    0x1FF8, 0x0FF0, 0x07E0, 0x03C0, 0x0180, 0x0000, 0x0000, 0x0000
};
static const uint16_t HEART_SMALL[16] = {
    0x0000, 0x0000, 0x0660, 0x0FF0, 0x0FF0, 0x0FF0, 0x07E0, 0x07E0,
    0x03C0, 0x0180, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000
};

static void anim_beating_heart(int duration_ms) {
    LOG_DIRECT("  [Animation] 1. Trai tim dap (Kem tieng tim dap)...\r\n");
    int elapsed = 0;
    while (elapsed < duration_ms) {
        fb_clear();
        draw_bitmap(HEART_BIG, true, false, false);
        draw_pixel(4, 3, true, true, true);
        draw_pixel(4, 4, true, true, true);
        trigger_sound(SOUND_HEARTBEAT);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(220));

        fb_clear();
        draw_bitmap(HEART_SMALL, true, false, false);
        draw_pixel(6, 4, true, true, true);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(140));

        fb_clear();
        draw_bitmap(HEART_BIG, true, false, false);
        draw_pixel(4, 3, true, true, true);
        draw_pixel(4, 4, true, true, true);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(200));

        fb_clear();
        draw_bitmap(HEART_SMALL, true, false, false);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(450));

        elapsed += (220 + 140 + 200 + 450);
    }
}

static const uint16_t SMILEY_OPEN[16] = {
    0x07E0, 0x1FF8, 0x3FFC, 0x73CE, 0x73CE, 0xFFFF, 0xFFFF, 0xFFFF,
    0xE007, 0xF00F, 0x7C3E, 0x7FFE, 0x3FFC, 0x1FF8, 0x07E0, 0x0000
};
static const uint16_t SMILEY_WINK[16] = {
    0x07E0, 0x1FF8, 0x3FFC, 0x73FE, 0x7386, 0xFFFF, 0xFFFF, 0xFFFF,
    0xE007, 0xF00F, 0x7C3E, 0x7FFE, 0x3FFC, 0x1FF8, 0x07E0, 0x0000
};

static void anim_winking_smiley(int duration_ms) {
    LOG_DIRECT("  [Animation] 2. Mat cuoi nhay mat (Kem tieng Chirp)...\r\n");
    int elapsed = 0;
    while (elapsed < duration_ms) {
        fb_clear();
        draw_bitmap(SMILEY_OPEN, true, true, false);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(800));

        fb_clear();
        draw_bitmap(SMILEY_WINK, true, true, false);
        trigger_sound(SOUND_SMILEY);
        fb_render(); vTaskDelay(pdMS_TO_TICKS(300));

        elapsed += 1100;
    }
}

static const uint16_t PACMAN_OPEN[16] = {
    0x03C0, 0x0FF0, 0x1FF8, 0x3FFC, 0x7FE0, 0x7F80, 0x7E00, 0x7C00,
    0x7C00, 0x7E00, 0x7F80, 0x7FE0, 0x3FFC, 0x1FF8, 0x0FF0, 0x03C0
};
static const uint16_t PACMAN_CLOSED[16] = {
    0x03C0, 0x0FF0, 0x1FF8, 0x3FFC, 0x7FFE, 0x7FFE, 0x7FFE, 0x7FFE,
    0x7FFE, 0x7FFE, 0x7FFE, 0x7FFE, 0x3FFC, 0x1FF8, 0x0FF0, 0x03C0
};

static void anim_pacman(int duration_ms) {
    LOG_DIRECT("  [Animation] 3. Pac-Man an keo (Kem am thanh Waka-waka)...\r\n");
    int elapsed = 0, step = 0;
    while (elapsed < duration_ms) {
        fb_clear();
        if (step % 2 == 0) {
            draw_bitmap(PACMAN_OPEN, true, true, false);
            trigger_sound(SOUND_PACMAN);
        } else {
            draw_bitmap(PACMAN_CLOSED, true, true, false);
        }

        draw_pixel(13, 7, false, true, true);
        draw_pixel(14, 7, false, true, true);
        draw_pixel(13, 8, false, true, true);
        draw_pixel(14, 8, false, true, true);

        fb_render(); vTaskDelay(pdMS_TO_TICKS(180));
        elapsed += 180; step++;
    }
}

static const uint16_t CLOUD_BMP[16] = {
    0x0000, 0x0000, 0x0780, 0x1FE0, 0x3FF8, 0x7FFC, 0xFFFF, 0xFFFF,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000
};

static void anim_rain_and_thunder(int duration_ms) {
    LOG_DIRECT("  [Animation] 4. May mua & Sam chop (Kem tieng sam)... \r\n");
    int elapsed = 0, drop_frame = 0;
    while (elapsed < duration_ms) {
        fb_clear();
        draw_bitmap(CLOUD_BMP, false, true, true);

        for (int x = 2; x < 15; x += 3) {
            int y = 8 + ((drop_frame + x) % 8);
            draw_pixel(x, y, false, false, true);
        }

        if (drop_frame % 14 == 0) {
            // Sam chop vang ruc
            draw_pixel(7, 8, true, true, false);
            draw_pixel(8, 9, true, true, false);
            draw_pixel(7, 10, true, true, false);
            draw_pixel(6, 11, true, true, false);
            draw_pixel(7, 12, true, true, false);
            draw_pixel(8, 13, true, true, false);
            trigger_sound(SOUND_THUNDER);
        }

        fb_render(); vTaskDelay(pdMS_TO_TICKS(120));
        elapsed += 120; drop_frame++;
    }
}

static void anim_equalizer(int duration_ms) {
    LOG_DIRECT("  [Animation] 5. Cot song Equalizer (Kem giai dieu 8-bit)...\r\n");
    int elapsed = 0;
    int peaks[16] = {0};
    trigger_sound(SOUND_EQUALIZER);

    while (elapsed < duration_ms) {
        fb_clear();
        for (int x = 0; x < 16; x++) {
            int height = 2 + (rand() % 14);
            if (height > peaks[x]) peaks[x] = height;
            else if (peaks[x] > 0) peaks[x]--;

            for (int y = 15; y >= (15 - height); y--) {
                if (y >= 11) draw_pixel(x, y, false, true, false);      // Xanh lá
                else if (y >= 5) draw_pixel(x, y, true, true, false);   // Vàng
                else draw_pixel(x, y, true, false, false);              // Đỏ đỉnh
            }
            if (peaks[x] > 0) {
                draw_pixel(x, 15 - peaks[x], true, true, true);
            }
        }
        fb_render(); vTaskDelay(pdMS_TO_TICKS(90));
        elapsed += 90;
    }
}

static void anim_doom_fire(int duration_ms) {
    LOG_DIRECT("  [Animation] 6. Ngon lua Doom Fire (Kem tieng lua reo)...\r\n");
    int elapsed = 0;
    uint8_t fire[16][16] = {0};
    trigger_sound(SOUND_FIRE);

    while (elapsed < duration_ms) {
        fb_clear();
        for (int x = 0; x < 16; x++) fire[x][15] = (rand() % 2 == 0) ? 3 : 2;

        for (int y = 0; y < 15; y++) {
            for (int x = 0; x < 16; x++) {
                int decay = rand() % 2;
                int src_x = (x + decay) % 16;
                int val = fire[src_x][y + 1];
                fire[x][y] = (val > decay) ? (val - decay) : 0;
            }
        }

        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                uint8_t intensity = fire[x][y];
                if (intensity == 3) draw_pixel(x, y, true, true, false);
                else if (intensity == 2) draw_pixel(x, y, true, false, false);
                else if (intensity == 1) draw_pixel(x, y, true, false, false);
            }
        }

        fb_render(); vTaskDelay(pdMS_TO_TICKS(80));
        elapsed += 80;
    }
}
#endif // !AUDIO_NOTE_TEST_ONLY

// ============================================================================
// TASK ĐIỀU KHIỂN CHÍNH
// ============================================================================
static void display_task(void *pvParameters) {
    vTaskDelay(pdMS_TO_TICKS(500));

    // Khoi tao I2S truoc de MCLK on dinh, roi moi quet I2C & cau hinh ES8388 truoc khi bat LED
    init_i2s();
    vTaskDelay(pdMS_TO_TICKS(50));
    scan_and_init_i2c();

    if (s_es8388_ready) {
        if (!init_es8388()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            scan_and_init_i2c();
            init_es8388();
        }
    }

    if (s_i2c_ready) {
        LOG_DIRECT("=== KHOI TAO 4 CHIP HT16D35A QUA PI4IOE5V6416 ===\r\n");
        for (int i = 0; i < NUM_ICS; i++) {
            init_ht16d35a(i);
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        LOG_DIRECT("=== KHOI TAO HT16D35A THANH CONG! ===\r\n");
    }

    uint32_t round = 0;
    while (1) {
        if (!s_i2c_ready || !s_es8388_inited) {
            LOG_DIRECT("[Quet I2C] Dang tim / khoi phuc I2C (PI4=%d, ES=%d)...\r\n",
                       s_i2c_ready ? 1 : 0, s_es8388_inited ? 1 : 0);
            scan_and_init_i2c();
            if (s_es8388_ready && !s_es8388_inited) {
                init_es8388();
            }
            if (s_i2c_ready) {
                for (int i = 0; i < NUM_ICS; i++) {
                    init_ht16d35a(i);
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
            }
            if (!s_i2c_ready && !s_es8388_inited) {
                vTaskDelay(pdMS_TO_TICKS(1500));
                continue;
            }
        }

#if AUDIO_ALIEN_VOICE_TEST
        if (round == 0) {
            fb_clear();
            draw_char('1', false, true, false);
            fb_render();
            LOG_DIRECT("[BOOT] Hien & doc so '1' khi khoi dong (Muc 2: OUT=0x1A -6dB)...\r\n");
            play_char_voice('1');
            vTaskDelay(pdMS_TO_TICKS(250));
            check_es8388_health("BootSound1");

            probe_3axis_sensor();
            lis3dh_init_and_probe_int();
            probe_cr95hf_nfc();
        }
        round++;

        if (s_lis3dh_ready) {
            static uint8_t prev_p0 = 0xFF, prev_p1 = 0xFF;
            static int prev_g2 = -1;
            static uint32_t frame_cnt = 0;

            int16_t x_mg = 0, y_mg = 0, z_mg = 0;
            uint8_t raw6[6] = {0};
            if (lis3dh_read_xyz_mg(&x_mg, &y_mg, &z_mg, raw6)) {
                int32_t mag = isqrt32((int64_t)x_mg * x_mg + (int64_t)y_mg * y_mg + (int64_t)z_mg * z_mg);
                int ax = abs((int)x_mg), ay = abs((int)y_mg);
                bool is_shake = (abs((int)(mag - 1000)) > 450);
                bool is_flat  = (ax < 180 && ay < 180);
                bool is_steep = (ax > 650 || ay > 650);

                // Ve thuy binh / qua bong 2x2 lan theo do nghieng tren ma tran 16x16
                int bx = 7 + (x_mg * 7) / 800;
                int by = 7 + (y_mg * 7) / 800;
                if (bx < 0) bx = 0; else if (bx > 14) bx = 14;
                if (by < 0) by = 0; else if (by > 14) by = 14;

                fb_clear();
                // 4 diem moc goc xanh duong + tam khung
                draw_pixel(0, 0, false, false, true);
                draw_pixel(15, 0, false, false, true);
                draw_pixel(0, 15, false, false, true);
                draw_pixel(15, 15, false, false, true);
                draw_pixel(7, 7, false, false, true);
                draw_pixel(8, 8, false, false, true);

                // Mau bong 2x2: Xanh la = phang, Vang = nghieng, Do = nghieng manh / lac
                bool br = is_shake || is_steep || !is_flat;
                bool bg = !is_shake && !is_steep;
                bool bb = false;
                if (is_shake) { br = true; bg = false; bb = true; } // Hong tim khi lac manh

                draw_pixel(bx,     by,     br, bg, bb);
                draw_pixel(bx + 1, by,     br, bg, bb);
                draw_pixel(bx,     by + 1, br, bg, bb);
                draw_pixel(bx + 1, by + 1, br, bg, bb);
                fb_render();

                // Theo doi thay doi muc logic tren PI4IOE5V6416 & ESP32 GPIO 2 (phat hien nut nhan / INT)
                uint8_t cur_p0 = 0, cur_p1 = 0;
                pi4ioe_read_byte(0x00, &cur_p0);
                pi4ioe_read_byte(0x01, &cur_p1);
                cur_p0 &= 0xF0;
                int cur_g2 = gpio_get_level(GPIO_NUM_2);

                if (prev_g2 == -1) {
                    prev_p0 = cur_p0;
                    prev_p1 = cur_p1;
                    prev_g2 = cur_g2;
                    LOG_DIRECT("[PIN WATCH] Bat dau theo doi PI4IOE (P0=0x%02X P1=0x%02X) & GPIO2=%d (bam nut hoac lac mach de kiem tra)\r\n",
                               cur_p0, cur_p1, cur_g2);
                } else {
                    uint8_t d0 = cur_p0 ^ prev_p0;
                    uint8_t d1 = cur_p1 ^ prev_p1;
                    for (int b = 4; b < 8; b++) {
                        if (d0 & (1 << b)) {
                            LOG_DIRECT("[PIN CHANGE] PI4IOE P0_%d (Pin %d): %d -> %d\r\n",
                                       b, b + 1, (prev_p0 >> b) & 1, (cur_p0 >> b) & 1);
                        }
                    }
                    for (int b = 0; b < 8; b++) {
                        if (d1 & (1 << b)) {
                            LOG_DIRECT("[PIN CHANGE] PI4IOE P1_%d (Pin %d): %d -> %d\r\n",
                                       b, b + 10, (prev_p1 >> b) & 1, (cur_p1 >> b) & 1);
                        }
                    }
                    if (cur_g2 != prev_g2) {
                        LOG_DIRECT("[PIN CHANGE] ESP32 GPIO 2: %d -> %d\r\n", prev_g2, cur_g2);
                    }
                    prev_p0 = cur_p0;
                    prev_p1 = cur_p1;
                    prev_g2 = cur_g2;
                }

                // In toa do X/Y/Z moi ~400ms (hoac ngay lap tuc khi lac manh)
                if ((frame_cnt % 8 == 0) || is_shake) {
                    const char *dir = is_shake ? "LAC!" :
                                      (is_flat ? (z_mg < -500 ? "UP NGUOC" : "PHANG") :
                                      (ax >= ay ? (x_mg > 0 ? "NGHIENG +X" : "NGHIENG -X")
                                                : (y_mg > 0 ? "NGHIENG +Y" : "NGHIENG -Y")));
                    if (frame_cnt == 0) {
                        LOG_DIRECT("[3AXIS] X=%5dmg Y=%5dmg Z=%5dmg | G=%4ldmg | Ball=(%2d,%2d) | %s | RAW=%02X %02X %02X %02X %02X %02X\r\n",
                                   (int)x_mg, (int)y_mg, (int)z_mg, (long)mag, bx, by, dir,
                                   raw6[0], raw6[1], raw6[2], raw6[3], raw6[4], raw6[5]);
                    } else {
                        LOG_DIRECT("[3AXIS] X=%5dmg Y=%5dmg Z=%5dmg | G=%4ldmg | Ball=(%2d,%2d) | %s\r\n",
                                   (int)x_mg, (int)y_mg, (int)z_mg, (long)mag, bx, by, dir);
                    }
                }
                frame_cnt++;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        } else {
            vTaskDelay(pdMS_TO_TICKS(2000));
            lis3dh_init_and_probe_int();
        }
#elif AUDIO_NOTE_TEST_ONLY
        if (round == 0) {
            fb_clear();
            fb_render();
            LOG_DIRECT("[TEST] LED TAT: Phat 8 not Do-Re-Mi-Fa-Sol-La-Si-Do (Am sac nhac cu, vol=9500, OUT=0x16)...\r\n");
            const uint16_t scale8[] = {523, 587, 659, 698, 784, 880, 988, 1046};
            for (int n = 0; n < 8; n++) {
                play_note_ex(scale8[n], 300, 9500, true);
                play_silence(70);
            }
            play_silence(400);
        }

        round++;
        LOG_DIRECT(">>> TEST NOT NHAC SACH VONG %lu <<<\r\n", (unsigned long)round);

        const uint16_t scale8[] = {523, 587, 659, 698, 784, 880, 988, 1046};

        // Muc 1: Xanh la - Sin thuan 16-bit noi suy, vol=9500
        fb_clear();
        draw_char('1', false, true, false);
        fb_render();
        LOG_DIRECT("[TEST] Muc 1 (Xanh la - Sin thuan 16-bit, vol=9500): Do..Do\r\n");
        for (int n = 0; n < 8; n++) {
            play_note_ex(scale8[n], 280, 9500, false);
            play_silence(65);
        }
        play_silence(300);
        vTaskDelay(pdMS_TO_TICKS(600));

        // Muc 2: Vang - Am sac hai chuan hoa dinh, vol=9500
        fb_clear();
        draw_char('2', true, true, false);
        fb_render();
        LOG_DIRECT("[TEST] Muc 2 (Vang - Am sac hai chuan hoa dinh, vol=9500): Do..Do\r\n");
        for (int n = 0; n < 8; n++) {
            play_note_ex(scale8[n], 280, 9500, true);
            play_silence(65);
        }
        play_silence(300);
        vTaskDelay(pdMS_TO_TICKS(600));

        // Muc 3: Xanh ngoc - Giai dieu Ode to Joy, am sac hai, vol=11500
        fb_clear();
        draw_char('3', false, true, true);
        fb_render();
        LOG_DIRECT("[TEST] Muc 3 (Xanh ngoc - Giai dieu Ode to Joy, vol=11500): 15 not\r\n");
        const uint16_t joy_notes[] = {659, 659, 698, 784, 784, 698, 659, 587, 523, 523, 587, 659, 659, 587, 587};
        const uint16_t joy_durs[]  = {240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 240, 340, 140, 440};
        for (int n = 0; n < 15; n++) {
            play_note_ex(joy_notes[n], joy_durs[n], 11500, true);
            play_silence(45);
        }
        play_silence(300);
        vTaskDelay(pdMS_TO_TICKS(600));

        check_es8388_health("AfterNoteTest");
#else
        round++;
        LOG_DIRECT(">>> DEMO VONG %lu <<<\r\n", (unsigned long)round);
        trigger_sound(SOUND_STARTUP);
        vTaskDelay(pdMS_TO_TICKS(200));
        test_full_colors();
        test_digits_0_to_9();
        test_words_esp_ok();
        anim_beating_heart(4000);
        anim_winking_smiley(3300);
        anim_pacman(3000);
        anim_rain_and_thunder(4000);
        anim_equalizer(6000);
        anim_doom_fire(4000);
        check_es8388_health("AfterDemo");
#endif
    }
}

extern "C" void app_main(void) {
    // Đặt stdout sang Non-blocking
    int flags = fcntl(fileno(stdout), F_GETFL, 0);
    fcntl(fileno(stdout), F_SETFL, flags | O_NONBLOCK);

    vTaskDelay(pdMS_TO_TICKS(1000));

    LOG_DIRECT("\r\n\r\n======================================================\r\n");
    LOG_DIRECT("  FIRMWARE MA TRAN LED 16x16 RGB + AM THANH ES8388 DAC\r\n");
    LOG_DIRECT("  LED: CLK=GPIO 1, DIO=GPIO 0 | I2C: SDA=GPIO 20, SCL=GPIO 21\r\n");
    LOG_DIRECT("  I2S DAC: MCLK=GPIO 8, BCLK=GPIO 5, DOUT=GPIO 6, WS=GPIO 7\r\n");
    LOG_DIRECT("======================================================\r\n\r\n");

    // 1. Cấu hình chân SPI HT16D35A
    gpio_reset_pin(PIN_CLK);
    gpio_reset_pin(PIN_DIO);
    gpio_set_direction(PIN_CLK, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_DIO, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_CLK, 0);
    gpio_set_level(PIN_DIO, 0);

    // 2. Khoi tao mutex I2C & hang doi am thanh do dai 1 (ho tro xQueueOverwrite)
    s_i2c_mutex = xSemaphoreCreateRecursiveMutex();
    s_sound_queue = xQueueCreate(1, sizeof(sound_effect_t));

    // 4. Tạo task âm thanh chạy độc lập
    xTaskCreate(audio_task, "audio_task", 4096, NULL, 6, NULL);

    // 5. Chạy task điều khiển hiển thị
    xTaskCreate(display_task, "display_task", 6144, NULL, 5, NULL);
}
