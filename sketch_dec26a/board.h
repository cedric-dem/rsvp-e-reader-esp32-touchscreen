// Waveshare ESP32-C6-Touch-LCD-1.47: pins, screen controller, touch screen and SD card.
// The version without "Touch" has other pins and another screen controller.
#pragma once

#include <Arduino.h>
#include <FS.h>
#include <Wire.h>
#include <vfs_api.h>
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_vfs_fat.h"

#if !CONFIG_IDF_TARGET_ESP32C6
#error "Select the board ESP32C6 Dev Module"
#endif

const spi_host_device_t LCD_HOST = SPI2_HOST;

// The screen and the SD card share the same SPI bus
const int LCD_MOSI = 2, LCD_SCLK = 1, LCD_MISO = 3, LCD_CS = 14, LCD_DC = 15, LCD_RES = 22;
const int LCD_BL = 23;
const int SD_CS = 4;
const int TOUCH_SDA = 18, TOUCH_SCL = 19, TOUCH_RES = 20, TOUCH_INT = 21;
const uint8_t TOUCH_ADDRESS = 0x63;
const int BATTERY_PIN = 0;
const int BOOT_BUTTON = 9;  // LOW when pressed; a normal button once the program runs

inline VFSImpl *const cardFiles = new VFSImpl();
inline fs::FS card{fs::FSImplPtr(cardFiles)};

// Before the screen is initialized: the card must ignore what is sent to the screen
inline void prepareCard() {
  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
}

// Mounts the card again each time, so that it can be changed while the reader is on.
// Arduino's SD library is not used, as it cannot share the bus with the driver of the screen.
inline void mountCard() {
  static const char *const FOLDER = "/sdcard";
  static sdmmc_card_t *mounted = nullptr;
  if (mounted) esp_vfs_fat_sdcard_unmount(FOLDER, mounted);
  mounted = nullptr;
  cardFiles->mountpoint(nullptr);

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = LCD_HOST;
  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.host_id = LCD_HOST;
  slot.gpio_cs = (gpio_num_t)SD_CS;
  esp_vfs_fat_mount_config_t config = {};
  config.max_files = 5;
  esp_err_t error = esp_vfs_fat_sdspi_mount(FOLDER, &host, &slot, &config, &mounted);
  if (error == ESP_OK) {
    cardFiles->mountpoint(FOLDER);
  } else {
    mounted = nullptr;
    prepareCard();  // the driver has released the pin
    Serial.printf("Cannot read the SD card: %s\n", esp_err_to_name(error));
  }
}

// The JD9853 controller understands the commands of the ST7789, but needs its own settings first.
// The values come from Waveshare's examples for this board.
inline void initController(esp_lcd_panel_io_handle_t io, esp_lcd_panel_handle_t) {
  struct Command {
    uint8_t code, size, data[32];
  };
  static const Command COMMANDS[] = {
    {0xDF, 2, {0x98, 0x53}},
    {0xB2, 1, {0x23}},
    {0xB7, 4, {0x00, 0x47, 0x00, 0x6F}},
    {0xBB, 6, {0x1C, 0x1A, 0x55, 0x73, 0x63, 0xF0}},
    {0xC0, 2, {0x44, 0xA4}},
    {0xC1, 1, {0x16}},
    {0xC3, 8, {0x7D, 0x07, 0x14, 0x06, 0xCF, 0x71, 0x72, 0x77}},
    {0xC4, 12, {0x00, 0x00, 0xA0, 0x79, 0x0B, 0x0A, 0x16, 0x79, 0x0B, 0x0A, 0x16, 0x82}},
    {0xC8, 32, {0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28, 0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00,
                0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28, 0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00}},
    {0xD0, 5, {0x04, 0x06, 0x6B, 0x0F, 0x00}},
    {0xD7, 2, {0x00, 0x30}},
    {0xE6, 1, {0x14}},
    {0xDE, 1, {0x01}},
    {0xB7, 5, {0x03, 0x13, 0xEF, 0x35, 0x35}},
    {0xC1, 3, {0x14, 0x15, 0xC0}},
    {0xC2, 2, {0x06, 0x3A}},
    {0xC4, 2, {0x72, 0x12}},
    {0xBE, 1, {0x00}},
    {0xDE, 1, {0x02}},
    {0xE5, 3, {0x00, 0x02, 0x00}},
    {0xE5, 3, {0x01, 0x02, 0x00}},
    {0xDE, 1, {0x00}},
    {0x35, 1, {0x00}},
    {0x3A, 1, {0x05}},  // RGB565
    {0xDE, 1, {0x02}},
    {0xE5, 3, {0x00, 0x02, 0x00}},
    {0xDE, 1, {0x00}},
  };
  ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, 0x11, nullptr, 0));  // wakes up
  delay(120);
  for (const Command &command : COMMANDS) {
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, command.code, command.data, command.size));
  }
}

// ---------- Touch screen (AXS5106L) ----------

inline TaskHandle_t touchTask = nullptr;  // the task that waits for the touches

inline void IRAM_ATTR onTouchInterrupt() {
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(touchTask, &woken);
  portYIELD_FROM_ISR(woken);
}

// To call from the task that will use waitTouch()
inline void initTouch() {
  touchTask = xTaskGetCurrentTaskHandle();
  pinMode(TOUCH_RES, OUTPUT);
  digitalWrite(TOUCH_RES, LOW);
  delay(200);
  digitalWrite(TOUCH_RES, HIGH);
  delay(300);
  if (!Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000)) Serial.println("Cannot start the touch screen");
  Wire.setTimeOut(20);
  pinMode(TOUCH_INT, INPUT_PULLUP);
  attachInterrupt(TOUCH_INT, onTouchInterrupt, FALLING);
}

// The controller signals each new position. Returns false if there is none within "waitMs".
inline bool waitTouch(uint32_t waitMs) {
  return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(waitMs)) > 0 || digitalRead(TOUCH_INT) == LOW;
}

// Reads the position of the first finger, in the axes of the touch panel. Returns false if nothing touches it.
inline bool readTouch(int *x, int *y) {
  uint8_t data[14];  // unused byte, number of fingers, then 6 bytes for each of 2 fingers
  Wire.beginTransmission(TOUCH_ADDRESS);
  Wire.write(0x01);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(TOUCH_ADDRESS, sizeof(data)) != sizeof(data)) return false;
  Wire.readBytes(data, sizeof(data));
  if (data[1] == 0) return false;
  *x = (data[2] & 0x0F) << 8 | data[3];
  *y = (data[4] & 0x0F) << 8 | data[5];
  return true;
}
