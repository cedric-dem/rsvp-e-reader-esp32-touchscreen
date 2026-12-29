// What differs between the supported boards: pins, screen controller, SD card and memory.
// The board is recognized from the one selected in the Arduino IDE.
#pragma once

#include <Arduino.h>
#include <FS.h>
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

const spi_host_device_t LCD_HOST = SPI2_HOST;

#if CONFIG_IDF_TARGET_ESP32S3
// ---------- Waveshare ESP32-S3-LCD-1.47B ----------

#include <SD_MMC.h>

#define USE_ESP_JPEG 1  // Espressif's fast decoder

const int LCD_MOSI = 45, LCD_SCLK = 40, LCD_MISO = -1, LCD_CS = 42, LCD_DC = 41, LCD_RES = 39;
const int LCD_BL = 46;  // 46 on the 1.47B, but 48 on the 1.47 without "B"
const int SD_CLK = 14, SD_CMD = 15, SD_D0 = 16, SD_D1 = 18, SD_D2 = 17, SD_D3 = 21;
const int BUTTON = 0;       // BOOT
const int BATTERY_PIN = 1;

const uint32_t BIG_MEMORY = MALLOC_CAP_SPIRAM;  // where the large buffers are
const char *const MEMORY_HINT = " (is PSRAM enabled?)";
const size_t VIDEO_BUFFER_SIZE = 512 * 1024;  // largest frame accepted

inline fs::FS &card = SD_MMC;

// Before the screen is initialized
inline void prepareCard() {
  if (!SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0, SD_D1, SD_D2, SD_D3)) Serial.println("Wrong SD card pins");
}

// Mounts the card again each time, so that it can be changed while the reader is on
inline void mountCard() {
  SD_MMC.end();
  if (!SD_MMC.begin("/sdcard")) Serial.println("Cannot read the SD card");
}

inline void initController(esp_lcd_panel_io_handle_t, esp_lcd_panel_handle_t panel) {
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
}

#elif CONFIG_IDF_TARGET_ESP32C6
// ---------- Waveshare ESP32-C6-Touch-LCD-1.47 ----------
// The version without "Touch" has other pins and another screen controller.

#include <vfs_api.h>
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"

#define USE_ESP_JPEG 0  // doesn't exist for this chip: see jpeg_decoder.h

// The screen and the SD card share the same SPI bus
const int LCD_MOSI = 2, LCD_SCLK = 1, LCD_MISO = 3, LCD_CS = 14, LCD_DC = 15, LCD_RES = 22;
const int LCD_BL = 23;
const int SD_CS = 4;
const int BUTTON = 9;       // BOOT
const int BATTERY_PIN = 0;

const uint32_t BIG_MEMORY = MALLOC_CAP_8BIT;  // no PSRAM
const char *const MEMORY_HINT = "";
const size_t VIDEO_BUFFER_SIZE = 96 * 1024;  // largest frame accepted, about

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

#else
#error "Select an ESP32-S3 or ESP32-C6 board"
#endif
