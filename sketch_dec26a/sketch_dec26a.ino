// RSVP e-reader for the Waveshare ESP32-S3-LCD-1.47B (172x320 screen, used in landscape)
//
// Arduino IDE board: "Waveshare ESP32-S3-LCD-1.47"
// Library          : U8g2 (only used for its fonts and drawing functions)
//
// BOOT button: 1 click = selection down, 2 clicks = open or apply the selected item, 3 clicks = back

#include <U8g2lib.h>
#include <algorithm>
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

// Themes
struct Theme {
  uint32_t base;     // background + text of the selected item
  uint32_t surface;  // background of the other items
  uint32_t accent;   // regular text + background of the selected item
};

enum { THEME_DARK, THEME_LIGHT, THEME_MATRIX, THEME_PASTEL, THEME_SEPIA, THEME_RED, THEME_BLUE, THEME_AMBER, THEME_COUNT };

const Theme THEMES[THEME_COUNT] = {
  {0x0F0F0F, 0x2A2A2A, 0xFFFFFF},  // dark
  {0xF2F2F2, 0xD9D9D9, 0x111111},  // light
  {0x000000, 0x0A1F0A, 0x00FF41},  // matrix: green text on a black background
  {0xFBF5F8, 0xE4D8F2, 0x5B3E70},  // pastel: blush-pink background, lavender items, deep plum text
  {0xF5EBD7, 0xE4CFA6, 0x4A3221},  // sepia: aged paper and dark brown ink, easy on the eyes
  {0x000000, 0x260707, 0xFF3B30},  // red: keeps night vision for reading in the dark
  {0x000000, 0x08142B, 0x4DA3FF},  // blue: blue text on a black background
  {0x0A0700, 0x2B1D00, 0xFFB000},  // amber: like an old phosphor terminal
};
int theme = THEME_DARK;

// Menu items, in the order of the screen
enum { MAIN_BROWSE, MAIN_OPTIONS, MAIN_SHUTDOWN, MAIN_COUNT };
enum { OPTIONS_REVERSE, OPTIONS_BRIGHTNESS, OPTIONS_LANGUAGE, OPTIONS_THEME, OPTIONS_COUNT };

// Texts
struct Language {
  const char *code;
  const char *separator;  // between an option and its value
  const char *trueText, *falseText;
  const char *mainTitle;
  const char *mainItems[MAIN_COUNT];
  const char *optionsTitle;
  const char *optionsItems[OPTIONS_COUNT];
  const char *themeNames[THEME_COUNT];
};

const Language LANGUAGES[] = {
  {"EN", ": ", "True", "False",
   "Main menu", {"Browse files", "Options", "Shutdown"},
   "Options", {"Reverse screen", "Brightness", "Language", "Theme"},
   {"Dark", "Light", "Matrix", "Pastel", "Sepia", "Red", "Blue", "Amber"}},
  {"FR", " : ", "Vrai", "Faux",
   "Menu principal", {"Parcourir les fichiers", "Options", "Éteindre"},
   "Options", {"Inverser l'écran", "Luminosité", "Langue", "Thème"},
   {"Sombre", "Clair", "Matrix", "Pastel", "Sépia", "Rouge", "Bleu", "Ambre"}},
  {"ES", ": ", "Verdadero", "Falso",
   "Menú principal", {"Explorar archivos", "Opciones", "Apagar"},
   "Opciones", {"Invertir pantalla", "Brillo", "Idioma", "Tema"},
   {"Oscuro", "Claro", "Matrix", "Pastel", "Sepia", "Rojo", "Azul", "Ámbar"}},
};
const int LANGUAGE_COUNT = sizeof(LANGUAGES) / sizeof(LANGUAGES[0]);
int language = 0;  // position in LANGUAGES

// Menus
struct Menu {
  int count;
  int selected;
};

Menu mainMenu = {MAIN_COUNT, 0};
Menu optionsMenu = {OPTIONS_COUNT, 0};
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

// 0xRRGGBB -> RGB565, with the high byte first as the screen expects
uint16_t toScreenColor(uint32_t rgb) {
  uint16_t color = ((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F);
  return __builtin_bswap16(color);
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

// Draws a text centered horizontally
void drawCentered(int y, const char *text) {
  u8g2_DrawUTF8(&canvas, (WIDTH - u8g2_GetUTF8Width(&canvas, text)) / 2, y, text);
}

// Paints what U8g2 has drawn with a color (0xRRGGBB), then clears the canvas for the next layer
void paintLayer(uint32_t rgb) {
  uint16_t color = toScreenColor(rgb);
  for (int y = 0; y < HEIGHT; y++) {
    for (int x = 0; x < WIDTH; x++) {
      if (canvasBuffer[(y / 8) * WIDTH + x] & (1 << (y % 8))) pixels[y * WIDTH + x] = color;
    }
  }
  u8g2_ClearBuffer(&canvas);
}

void drawMenu() {
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  bool inOptions = menu == &optionsMenu;
  const char *const *items = inOptions ? lang.optionsItems : lang.mainItems;
  int width = WIDTH - 2 * ITEM_MARGIN;
  int height = (ITEMS_BOTTOM - ITEMS_TOP - (menu->count - 1) * ITEM_GAP) / menu->count;

  // Background
  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);

  // Boxes of the items that are not selected
  for (int i = 0; i < menu->count; i++) {
    if (i != menu->selected) u8g2_DrawRBox(&canvas, ITEM_MARGIN, ITEMS_TOP + i * (height + ITEM_GAP), width, height, 6);
  }
  paintLayer(colors.surface);

  // Title. The "_tf" fonts have the accented letters.
  u8g2_SetFont(&canvas, u8g2_font_helvB18_tf);
  drawCentered(28, inOptions ? lang.optionsTitle : lang.mainTitle);
  u8g2_DrawHLine(&canvas, ITEM_MARGIN, 38, width);

  // Texts, and box of the selected item
  u8g2_SetFont(&canvas, u8g2_font_helvB14_tf);
  for (int i = 0; i < menu->count; i++) {
    const char *value = "";  // current value of the option
    char percentage[8];
    if (inOptions && i == OPTIONS_REVERSE) {
      value = screenReversed ? lang.trueText : lang.falseText;
    } else if (inOptions && i == OPTIONS_BRIGHTNESS) {
      snprintf(percentage, sizeof(percentage), "%d%%", BRIGHTNESS_LEVELS[brightnessLevel]);
      value = percentage;
    } else if (inOptions && i == OPTIONS_LANGUAGE) {
      value = lang.code;
    } else if (inOptions && i == OPTIONS_THEME) {
      value = lang.themeNames[theme];
    }
    char text[48];
    snprintf(text, sizeof(text), "%s%s%s", items[i], value[0] ? lang.separator : "", value);

    int top = ITEMS_TOP + i * (height + ITEM_GAP);
    if (i == menu->selected) {
      u8g2_DrawRBox(&canvas, ITEM_MARGIN, top, width, height, 6);
      u8g2_SetDrawColor(&canvas, 0);  // the text is cut out of the box, which shows the background
    }
    drawCentered(top + (height + ITEM_TEXT_HEIGHT) / 2, text);
    u8g2_SetDrawColor(&canvas, 1);
  }
  paintLayer(colors.accent);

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
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_LANGUAGE) {
    language = (language + 1) % LANGUAGE_COUNT;
    drawMenu();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_THEME) {
    theme = (theme + 1) % THEME_COUNT;
    drawMenu();
  }
  // TODO: Browse files and Shutdown do nothing for now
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