// RSVP e-reader for the Waveshare ESP32-S3-LCD-1.47B (172x320 screen, used in landscape)
//
// Arduino IDE board: "Waveshare ESP32-S3-LCD-1.47"
// Library          : U8g2 (only used for its fonts and drawing functions)
//
// BOOT button: 1 click = selection down, 2 clicks = open or apply the selected item, 3 clicks = back

#include <U8g2lib.h>
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

// Screen pins
const int LCD_MOSI = 45, LCD_SCLK = 40, LCD_CS = 42, LCD_DC = 41, LCD_RES = 39;
const int LCD_BL = 46;  // 46 on the 1.47B, but 48 on the 1.47 without "B"

const int BUTTON = 0;  // BOOT

const int WIDTH = 320;
const int HEIGHT = 172;
const size_t SCREEN_SIZE = WIDTH * HEIGHT * sizeof(uint16_t);

// Clicks
const uint32_t DEBOUNCE_MS = 25;
const uint32_t CLICK_GAP_MS = 400;        // longest pause between two clicks of the same series
const uint32_t CLICK_SERIES_MS = 5000;    // longest duration of a whole series
const int MAX_CLICKS = 3;

// Colors (RGB565)
const uint16_t COLOR_BACKGROUND = 0x0000;
const uint16_t COLOR_TEXT = 0xFFFF;

// Menus
struct Menu {
  const char *title;
  const char *const *items;
  int count;
  int selected;
};

const char *const MAIN_ITEMS[] = {"Browse files", "Options", "Shutdown"};
const char *const OPTIONS_ITEMS[] = {"Reverse screen", "Brightness", "Language", "Theme"};
enum { MAIN_BROWSE, MAIN_OPTIONS, MAIN_SHUTDOWN };  // same order as MAIN_ITEMS
enum { OPTIONS_REVERSE, OPTIONS_BRIGHTNESS, OPTIONS_LANGUAGE, OPTIONS_THEME };  // same order as OPTIONS_ITEMS

Menu mainMenu = {"Main menu", MAIN_ITEMS, sizeof(MAIN_ITEMS) / sizeof(MAIN_ITEMS[0]), 0};
Menu optionsMenu = {"Options", OPTIONS_ITEMS, sizeof(OPTIONS_ITEMS) / sizeof(OPTIONS_ITEMS[0]), 0};
Menu *menu = &mainMenu;  // the one on screen

// The items share the space between ITEMS_TOP and ITEMS_BOTTOM
const int ITEMS_TOP = 48, ITEMS_BOTTOM = 166, ITEM_GAP = 5, ITEM_MARGIN = 12;
const int ITEM_TEXT_HEIGHT = 14;

bool screenReversed = false;  // true = rotated by 180 degrees

const int BRIGHTNESS_LEVELS[] = {20, 40, 60, 80, 100};  // percent
const int BRIGHTNESS_COUNT = sizeof(BRIGHTNESS_LEVELS) / sizeof(BRIGHTNESS_LEVELS[0]);
int brightnessLevel = BRIGHTNESS_COUNT - 1;  // position in BRIGHTNESS_LEVELS

// The backlight is dimmed by switching it on and off very fast (PWM)
const int BACKLIGHT_FREQUENCY = 5000;  // Hz
const int BACKLIGHT_BITS = 10;
const int BACKLIGHT_MAX = (1 << BACKLIGHT_BITS) - 1;

esp_lcd_panel_io_handle_t panelIo;
esp_lcd_panel_handle_t panel;
uint16_t *pixels;  // what is sent to the screen
uint8_t canvasBuffer[WIDTH * ((HEIGHT + 7) / 8)];  // what U8g2 draws, 1 bit per pixel
u8g2_t canvas;

// ---------- Screen ----------

// Sends the pixels, then waits until the buffer can be reused
void sendPixels() {
  ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, 0, WIDTH, HEIGHT, pixels));
  ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(panelIo, 0x00, nullptr, 0));
}

// Tells U8g2 the size of the screen; the pixels themselves are sent by sendPixels()
uint8_t virtualScreen(u8x8_t *u8x8, uint8_t msg, uint8_t, void *) {
  static u8x8_display_info_t info = {};
  if (msg == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
    info.tile_width = WIDTH / 8;
    info.tile_height = (HEIGHT + 7) / 8;
    info.pixel_width = WIDTH;
    info.pixel_height = HEIGHT;
    u8x8_d_helper_display_setup_memory(u8x8, &info);
  }
  return 1;
}

// Takes effect the next time the screen is drawn
void applyRotation() {
  ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, screenReversed, !screenReversed));
}

void applyBrightness() {
  ledcWrite(LCD_BL, BACKLIGHT_MAX * BRIGHTNESS_LEVELS[brightnessLevel] / 100);
}

void initScreen() {
  // The backlight stays off until the first menu is drawn
  if (!ledcAttach(LCD_BL, BACKLIGHT_FREQUENCY, BACKLIGHT_BITS)) Serial.println("Cannot control the backlight");
  ledcWrite(LCD_BL, 0);

  pixels = (uint16_t *)heap_caps_calloc(1, SCREEN_SIZE, MALLOC_CAP_DMA);
  if (!pixels) {
    Serial.println("Not enough memory for the screen");
    abort();
  }

  spi_bus_config_t bus = {};
  bus.sclk_io_num = LCD_SCLK;
  bus.mosi_io_num = LCD_MOSI;
  bus.miso_io_num = -1;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = SCREEN_SIZE;
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_spi_config_t io = {};
  io.cs_gpio_num = (gpio_num_t)LCD_CS;
  io.dc_gpio_num = (gpio_num_t)LCD_DC;
  io.spi_mode = 0;
  io.pclk_hz = 80 * 1000 * 1000;
  io.trans_queue_depth = 10;
  io.lcd_cmd_bits = 8;
  io.lcd_param_bits = 8;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io, &panelIo));

  esp_lcd_panel_dev_config_t cfg = {};
  cfg.reset_gpio_num = (gpio_num_t)LCD_RES;
  cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  cfg.bits_per_pixel = 16;
  ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panelIo, &cfg, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  delay(120);
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
  ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, true));  // landscape
  applyRotation();
  ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel, 0, 34));

  u8g2_SetupDisplay(&canvas, virtualScreen, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);
  u8g2_SetupBuffer(&canvas, canvasBuffer, (HEIGHT + 7) / 8, u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
  u8g2_SetFontMode(&canvas, 1);  // transparent text background
}

// ---------- Menus ----------

void drawMenu() {
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);

  u8g2_SetFont(&canvas, u8g2_font_helvB18_tr);
  u8g2_DrawStr(&canvas, (WIDTH - u8g2_GetStrWidth(&canvas, menu->title)) / 2, 28, menu->title);
  u8g2_DrawHLine(&canvas, ITEM_MARGIN, 38, WIDTH - 2 * ITEM_MARGIN);

  u8g2_SetFont(&canvas, u8g2_font_helvB14_tr);
  int width = WIDTH - 2 * ITEM_MARGIN;
  int height = (ITEMS_BOTTOM - ITEMS_TOP - (menu->count - 1) * ITEM_GAP) / menu->count;
  for (int i = 0; i < menu->count; i++) {
    char text[32];
    if (menu == &optionsMenu && i == OPTIONS_REVERSE) {
      snprintf(text, sizeof(text), "%s: %s", menu->items[i], screenReversed ? "True" : "False");
    } else if (menu == &optionsMenu && i == OPTIONS_BRIGHTNESS) {
      snprintf(text, sizeof(text), "%s: %d%%", menu->items[i], BRIGHTNESS_LEVELS[brightnessLevel]);
    } else {
      snprintf(text, sizeof(text), "%s", menu->items[i]);
    }
    int top = ITEMS_TOP + i * (height + ITEM_GAP);
    if (i == menu->selected) {
      u8g2_DrawRBox(&canvas, ITEM_MARGIN, top, width, height, 6);
      u8g2_SetDrawColor(&canvas, 0);  // dark text on the filled box
    } else {
      u8g2_DrawRFrame(&canvas, ITEM_MARGIN, top, width, height, 6);
    }
    u8g2_DrawStr(&canvas, (WIDTH - u8g2_GetStrWidth(&canvas, text)) / 2, top + (height + ITEM_TEXT_HEIGHT) / 2, text);
    u8g2_SetDrawColor(&canvas, 1);
  }

  // 1 bit per pixel -> colors. The screen expects the high byte first.
  uint16_t on = __builtin_bswap16(COLOR_TEXT);
  uint16_t off = __builtin_bswap16(COLOR_BACKGROUND);
  for (int y = 0; y < HEIGHT; y++) {
    for (int x = 0; x < WIDTH; x++) {
      bool lit = canvasBuffer[(y / 8) * WIDTH + x] & (1 << (y % 8));
      pixels[y * WIDTH + x] = lit ? on : off;
    }
  }
  sendPixels();
}

// ---------- Button ----------

// To call continuously. Returns the number of clicks (1 to 3) once a series is finished, 0 otherwise.
// A series ends after CLICK_GAP_MS without a new click, or right away at the 3rd click.
int readClicks(bool rawDown, uint32_t now) {
  static bool lastRaw = false, down = false;
  static uint32_t lastChange = 0, seriesStart = 0, lastRelease = 0;
  static int clicks = 0;

  if (rawDown != lastRaw) {
    lastRaw = rawDown;
    lastChange = now;
  }

  if (rawDown != down && now - lastChange >= DEBOUNCE_MS) {
    down = rawDown;
    if (down) {
      if (clicks == 0) seriesStart = now;
    } else {
      clicks++;
      lastRelease = now;
    }
  }

  bool finished = clicks >= MAX_CLICKS
                  || (!down && !rawDown && now - lastRelease >= CLICK_GAP_MS)
                  || now - seriesStart >= CLICK_SERIES_MS;
  if (clicks == 0 || !finished) return 0;

  int result = clicks;
  clicks = 0;
  seriesStart = now;
  return result;
}

// 1 click: selection down, back to the first item after the last one
void onSingleClick() {
  menu->selected = (menu->selected + 1) % menu->count;
  drawMenu();
}

// 2 clicks: open or apply the selected item
void onDoubleClick() {
  if (menu == &mainMenu && mainMenu.selected == MAIN_OPTIONS) {
    optionsMenu.selected = 0;
    menu = &optionsMenu;
    drawMenu();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_REVERSE) {
    screenReversed = !screenReversed;
    applyRotation();
    drawMenu();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_BRIGHTNESS) {
    brightnessLevel = (brightnessLevel + 1) % BRIGHTNESS_COUNT;  // back to the minimum after the maximum
    applyBrightness();
    drawMenu();
  }
  // TODO: the other items do nothing for now
}

// 3 clicks: back to the main menu
void onTripleClick() {
  if (menu == &mainMenu) return;
  menu = &mainMenu;
  drawMenu();
}

// ---------- Main ----------

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON, INPUT_PULLUP);
  initScreen();
  drawMenu();
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  applyBrightness();
}

void loop() {
  switch (readClicks(digitalRead(BUTTON) == LOW, millis())) {
    case 1: onSingleClick(); break;
    case 2: onDoubleClick(); break;
    case 3: onTripleClick(); break;
  }
  delay(5);
}