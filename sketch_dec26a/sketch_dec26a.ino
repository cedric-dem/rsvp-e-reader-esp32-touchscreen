// RSVP e-reader for two Waveshare boards with a 172x320 screen, used in landscape (see board.h):
//
// - ESP32-C6-Touch-LCD-1.47. Arduino IDE board: "ESP32C6 Dev Module", with these settings in the Tools menu:
//   USB CDC On Boot "Enabled", Flash Size "8MB", Partition Scheme "8M with spiffs (3MB APP/1.5MB SPIFFS)"
// - ESP32-S3-LCD-1.47B. Arduino IDE board: "Waveshare ESP32-S3-LCD-1.47"
//
// Library: U8g2 (only used for its fonts and drawing functions)
//
// BOOT button: 1 click = selection down, 2 clicks = open or apply the selected item, 3 clicks = back
// While a video plays: 1 click = pause / resume, 3 clicks = back to the folder
//
// Videos: .mjpeg or .mjpg files, 320x172 at most, no sound
// Images: .jpg or .jpeg files, 2 clicks = back to the folder
// Books : .txt or .epub files, shown one word at a time,
//         2 clicks = next progress bar, 3 clicks = back to the folder

#include <Preferences.h>
#include <U8g2lib.h>
#include <algorithm>
#include <vector>
#include "esp32-hal-periman.h"
#include "board.h"
#include "book_reader.h"
#include "image_decoder.h"

const int WIDTH = 320;
const int HEIGHT = 172;
const size_t SCREEN_SIZE = WIDTH * HEIGHT * sizeof(uint16_t);

// Clicks
const uint32_t DEBOUNCE_MS = 25;
const uint32_t CLICK_GAP_MS = 400;        // longest pause between two clicks of the same series
const uint32_t CLICK_SERIES_MS = 5000;    // longest duration of a whole series
const int MAX_CLICKS = 3;

// Videos
const int VIDEO_FPS = 20;  // must match the fps= value given to ffmpeg, as .mjpeg files don't contain it
const size_t VIDEO_CHUNK_SIZE = 16 * 1024;    // read from the SD card at once
struct FrameReader;  // defined below; the Arduino IDE needs its name before the first function

// Books
const uint32_t WORDS_PER_MINUTE = 300;  // reading speed, in steps of 25
const uint32_t MIN_WORDS_PER_MINUTE = 100, MAX_WORDS_PER_MINUTE = 500;
const int PROGRESS_BAR_COUNT = 6;  // none, reading speed, chapter, mocks 3 and 4, battery
const int SPEED_BAR = 1;
const int CHAPTER_BAR = 2;
const int BATTERY_BAR = 5;
const int PROGRESS_PERCENT = 42;   // TODO: the real progress
const int PROGRESS_HEIGHT = 22;
int progressBar = 0;  // 0 = none
int bookChapter = 0, bookChapterCount = 0;  // of the word on the screen

// Battery: a 3.7 V lithium cell. Its voltage is divided by 3 (200K and 100K resistors) before the pin.
const int BATTERY_DIVIDER = 3;
const int BATTERY_MIN_MV = 2500, BATTERY_MAX_MV = 4500;  // no working lithium cell is outside of this range
const uint32_t BATTERY_PERIOD_MS = 5000;  // between two measurements
// Voltage of the cell at 0%, 5%, 10%... 100%. It doesn't depend on the capacity (800 mAh here).
constexpr int BATTERY_CURVE[] = {3270, 3610, 3690, 3710, 3730, 3750, 3770, 3790, 3800, 3820, 3840,
                                 3850, 3870, 3910, 3950, 3980, 4020, 4080, 4110, 4150, 4200};
const int BATTERY_CURVE_COUNT = sizeof(BATTERY_CURVE) / sizeof(BATTERY_CURVE[0]);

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
enum { MAIN_BROWSE, MAIN_GAMES, MAIN_OPTIONS, MAIN_SHUTDOWN, MAIN_COUNT };
enum { OPTIONS_REVERSE, OPTIONS_BRIGHTNESS, OPTIONS_LANGUAGE, OPTIONS_THEME, OPTIONS_COUNT };

// Games, in the order of the screen. Their names are the same in all languages.
const char *const GAMES[] = {"2048", "Break-brick", "Flappy Bird", "Frogger", "Pacman", "Pong", "Snake", "Space Invader", "Tetris"};
const int GAME_COUNT = sizeof(GAMES) / sizeof(GAMES[0]);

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
  const char *noCard, *emptyFolder;
  const char *loading;
  const char *reasons[REASON_COUNT];
};

const Language LANGUAGES[] = {
  {"EN", ": ", "True", "False",
   "Main menu", {"Browse files", "Games", "Options", "Shutdown"},
   "Options", {"Reverse screen", "Brightness", "Language", "Theme"},
   {"Dark", "Light", "Matrix", "Pastel", "Sepia", "Red", "Blue", "Amber"},
   "No readable SD card. Insert a card formatted as FAT32 (not exFAT), then open this menu again.", "Empty folder",
   "Loading...",
   {"The file cannot be read from the SD card. Is the card still in place?",
    "This is not a JPEG file, despite its name. Convert it to JPEG.",
    "Progressive JPEG: not supported. Save it again as a baseline JPEG.",
    "Color layout not supported. Save it again as JPEG 4:2:0.",
    "CMYK colors (for printing): not supported. Convert it to RGB.",
    "The file is damaged or incomplete. Copy it to the card again.",
    "Not enough memory: the file is too large. Reduce its size.",
    "The video is larger than 320x172. Convert it to a smaller size.",
    "No image was found in this video. Is it really an MJPEG file?",
    "The decoder cannot handle this file.",
    "This is not an EPUB file, despite its name, or it is incomplete.",
    "This book is protected (DRM), so it cannot be read here.",
    "No text was found in this file."}},
  {"FR", " : ", "Vrai", "Faux",
   "Menu principal", {"Parcourir les fichiers", "Jeux", "Options", "Éteindre"},
   "Options", {"Inverser l'écran", "Luminosité", "Langue", "Thème"},
   {"Sombre", "Clair", "Matrix", "Pastel", "Sépia", "Rouge", "Bleu", "Ambre"},
   "Carte SD illisible ou absente. Insérez une carte formatée en FAT32 (pas exFAT), puis rouvrez ce menu.", "Dossier vide",
   "Chargement...",
   {"Lecture du fichier impossible. La carte SD est-elle toujours en place ?",
    "Ce n'est pas un fichier JPEG, malgré son nom. Convertissez-le en JPEG.",
    "JPEG progressif : non géré. Réenregistrez-le en JPEG standard (baseline).",
    "Format de couleurs non géré. Réenregistrez l'image en JPEG 4:2:0.",
    "Couleurs CMJN (impression) : non gérées. Convertissez l'image en RVB.",
    "Fichier abîmé ou incomplet. Copiez-le de nouveau sur la carte.",
    "Mémoire insuffisante : fichier trop volumineux. Réduisez sa taille.",
    "La vidéo dépasse 320x172. Convertissez-la dans une taille plus petite.",
    "Aucune image trouvée dans cette vidéo. Est-ce bien un fichier MJPEG ?",
    "Le décodeur ne peut pas lire ce fichier.",
    "Ce n'est pas un fichier EPUB, malgré son nom, ou il est incomplet.",
    "Ce livre est protégé (DRM) : impossible de le lire ici.",
    "Aucun texte trouvé dans ce fichier."}},
  {"ES", ": ", "Verdadero", "Falso",
   "Menú principal", {"Explorar archivos", "Juegos", "Opciones", "Apagar"},
   "Opciones", {"Invertir pantalla", "Brillo", "Idioma", "Tema"},
   {"Oscuro", "Claro", "Matrix", "Pastel", "Sepia", "Rojo", "Azul", "Ámbar"},
   "Tarjeta SD ausente o ilegible. Inserte una tarjeta en formato FAT32 (no exFAT) y vuelva a abrir este menú.", "Carpeta vacía",
   "Cargando...",
   {"No se puede leer el archivo. ¿Sigue la tarjeta SD en su sitio?",
    "No es un archivo JPEG, a pesar de su nombre. Conviértalo a JPEG.",
    "JPEG progresivo: no compatible. Guárdelo de nuevo como JPEG estándar (baseline).",
    "Formato de color no compatible. Guarde la imagen como JPEG 4:2:0.",
    "Colores CMYK (impresión): no compatibles. Convierta la imagen a RGB.",
    "Archivo dañado o incompleto. Cópielo de nuevo en la tarjeta.",
    "Memoria insuficiente: archivo demasiado grande. Reduzca su tamaño.",
    "El vídeo supera 320x172. Conviértalo a un tamaño menor.",
    "No hay ninguna imagen en este vídeo. ¿Es realmente un archivo MJPEG?",
    "El decodificador no puede leer este archivo.",
    "No es un archivo EPUB, a pesar de su nombre, o está incompleto.",
    "Este libro está protegido (DRM): no se puede leer aquí.",
    "No hay ningún texto en este archivo."}},
};
const int LANGUAGE_COUNT = sizeof(LANGUAGES) / sizeof(LANGUAGES[0]);
int language = 0;  // position in LANGUAGES

// Menus
struct Menu {
  int count;
  int selected;
  int first;  // first item on screen, when they don't all fit
};

Menu mainMenu = {MAIN_COUNT, 0, 0};
Menu gamesMenu = {GAME_COUNT, 0, 0};
Menu optionsMenu = {OPTIONS_COUNT, 0, 0};
Menu browseMenu = {0, 0, 0};
Menu *menu = &mainMenu;  // the one on screen
const int MAX_ROWS = 4;  // items on screen at the same time; longer menus scroll

// Content of the folder shown by the browse menu
struct Entry {
  String name;
  bool isFolder;
};

std::vector<Entry> entries;
String currentFolder = "/";
bool folderReadable = false;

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
QueueHandle_t clickQueue;  // finished series of clicks, filled by clickTask()

// ---------- Settings ----------

// The settings are kept in the flash memory of the ESP32, so they survive a power cut and need no SD card.
// Lists are saved as positions: add new themes, languages or brightness levels at the end.
Preferences preferences;
const char *const SETTINGS_NAME = "settings";

// Returns a saved position, or the current one if there is none or if it is not valid anymore
int loadPosition(const char *key, int current, int count) {
  int position = preferences.getInt(key, current);
  return position >= 0 && position < count ? position : current;
}

void loadSettings() {
  if (!preferences.begin(SETTINGS_NAME, false)) {
    Serial.println("Cannot load the settings");
    return;
  }
  screenReversed = preferences.getBool("reversed", screenReversed);
  brightnessLevel = loadPosition("brightness", brightnessLevel, BRIGHTNESS_COUNT);
  language = loadPosition("language", language, LANGUAGE_COUNT);
  theme = loadPosition("theme", theme, THEME_COUNT);
  preferences.end();
}

// Values that did not change are not written again to the flash memory
void saveSettings() {
  bool saved = preferences.begin(SETTINGS_NAME, false);
  if (saved) {
    saved &= preferences.putBool("reversed", screenReversed) > 0;
    saved &= preferences.putInt("brightness", brightnessLevel) > 0;
    saved &= preferences.putInt("language", language) > 0;
    saved &= preferences.putInt("theme", theme) > 0;
    preferences.end();
  }
  if (!saved) Serial.println("Cannot save the settings");
}

// ---------- Screen ----------

// Sends the first w x h pixels to a part of the screen, then waits until the buffer can be reused
void drawPixels(int x, int y, int w, int h) {
  ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, x, y, x + w, y + h, pixels));
  ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(panelIo, 0x00, nullptr, 0));
}

void sendPixels() {
  drawPixels(0, 0, WIDTH, HEIGHT);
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

  // The JPEG decoder needs an aligned buffer, with some more lines than the screen
  pixels = (uint16_t *)heap_caps_aligned_calloc(16, 1, SCREEN_SIZE + 16 * WIDTH * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!pixels) {
    Serial.println("Not enough memory for the screen");
    abort();
  }

  spi_bus_config_t bus = {};
  bus.sclk_io_num = LCD_SCLK;
  bus.mosi_io_num = LCD_MOSI;
  bus.miso_io_num = LCD_MISO;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = SCREEN_SIZE;
  ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_spi_config_t io = {};
  io.cs_gpio_num = (gpio_num_t)LCD_CS;
  io.dc_gpio_num = (gpio_num_t)LCD_DC;
  io.spi_mode = 0;
  io.pclk_hz = 80 * 1000 * 1000;
  io.trans_queue_depth = 10;
  io.lcd_cmd_bits = 8;
  io.lcd_param_bits = 8;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io, &panelIo));

  esp_lcd_panel_dev_config_t cfg = {};
  cfg.reset_gpio_num = (gpio_num_t)LCD_RES;
  cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  cfg.bits_per_pixel = 16;
  ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panelIo, &cfg, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  delay(120);
  initController(panelIo, panel);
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

// Shortens a text with "..." until it fits, using the current font
String fitText(String text, int maxWidth) {
  const unsigned int MAX_BYTES = 80;  // never fits on the screen beyond that
  if (text.length() <= MAX_BYTES && u8g2_GetUTF8Width(&canvas, text.c_str()) <= maxWidth) return text;
  while (text.length() > 0) {
    // Removes the last character, which can be several bytes long in UTF-8
    unsigned int end = text.length() - 1;
    while (end > 0 && ((uint8_t)text[end] & 0xC0) == 0x80) end--;
    text.remove(end);
    if (text.length() <= MAX_BYTES && u8g2_GetUTF8Width(&canvas, (text + "...").c_str()) <= maxWidth) break;
  }
  return text + "...";
}

// Draws a text on as many lines as needed, using the current font. Returns the position of the line after it.
int drawParagraph(int y, int lineHeight, const String &text) {
  const int maxWidth = WIDTH - 2 * ITEM_MARGIN;
  String line;
  for (int start = 0; start < (int)text.length();) {
    int space = text.indexOf(' ', start);
    if (space < 0) space = text.length();
    String word = text.substring(start, space);
    start = space + 1;
    String longer = line.length() ? line + " " + word : word;
    if (line.length() && u8g2_GetUTF8Width(&canvas, longer.c_str()) > maxWidth) {
      drawCentered(y, line.c_str());
      y += lineHeight;
      longer = word;
    }
    line = longer;
  }
  drawCentered(y, fitText(line, maxWidth).c_str());
  return y + lineHeight;
}

String menuTitle() {
  const Language &lang = LANGUAGES[language];
  if (menu == &mainMenu) return lang.mainTitle;
  if (menu == &gamesMenu) return lang.mainItems[MAIN_GAMES];
  if (menu == &optionsMenu) return lang.optionsTitle;
  if (currentFolder == "/") return lang.mainItems[MAIN_BROWSE];
  return currentFolder.substring(currentFolder.lastIndexOf('/') + 1);
}

String itemText(int item, int maxWidth) {
  const Language &lang = LANGUAGES[language];
  if (menu == &mainMenu) return lang.mainItems[item];
  if (menu == &gamesMenu) return GAMES[item];

  if (menu == &browseMenu) {
    const Entry &entry = entries[item];
    if (!entry.isFolder) return fitText(entry.name, maxWidth);
    return fitText(entry.name, maxWidth - u8g2_GetUTF8Width(&canvas, "/")) + "/";
  }

  String text = String(lang.optionsItems[item]) + lang.separator;
  switch (item) {
    case OPTIONS_REVERSE: return text + (screenReversed ? lang.trueText : lang.falseText);
    case OPTIONS_BRIGHTNESS: return text + BRIGHTNESS_LEVELS[brightnessLevel] + "%";
    case OPTIONS_LANGUAGE: return text + lang.code;
    default: return text + lang.themeNames[theme];
  }
}

void drawMenu() {
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  bool scrolling = menu == &browseMenu || menu->count > MAX_ROWS;
  int width = WIDTH - 2 * ITEM_MARGIN;
  int rows = scrolling ? MAX_ROWS : menu->count;
  int height = (ITEMS_BOTTOM - ITEMS_TOP - (rows - 1) * ITEM_GAP) / rows;

  // Scrolls just enough to keep the selected item on screen
  if (menu->selected < menu->first) menu->first = menu->selected;
  if (menu->selected >= menu->first + rows) menu->first = menu->selected - rows + 1;
  int last = min(menu->first + rows, menu->count);  // excluded

  // Background
  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);

  // Boxes of the items that are not selected
  for (int i = menu->first; i < last; i++) {
    int top = ITEMS_TOP + (i - menu->first) * (height + ITEM_GAP);
    if (i != menu->selected) u8g2_DrawRBox(&canvas, ITEM_MARGIN, top, width, height, 6);
  }
  paintLayer(colors.surface);

  // Position in the list, such as "3/12". The "_tf" fonts have the accented letters.
  int titleWidth = width;
  u8g2_SetFont(&canvas, u8g2_font_helvB14_tf);
  if (scrolling && menu->count > 0) {
    String position = String(menu->selected + 1) + "/" + menu->count;
    int positionWidth = u8g2_GetUTF8Width(&canvas, position.c_str());
    u8g2_DrawUTF8(&canvas, WIDTH - ITEM_MARGIN - positionWidth, 28, position.c_str());
    titleWidth -= 2 * (positionWidth + 8);  // on both sides, as the title is centered
  }

  u8g2_SetFont(&canvas, u8g2_font_helvB18_tf);
  drawCentered(28, fitText(menuTitle(), titleWidth).c_str());
  u8g2_DrawHLine(&canvas, ITEM_MARGIN, 38, width);

  // Texts, and box of the selected item
  u8g2_SetFont(&canvas, u8g2_font_helvB14_tf);
  if (menu->count == 0) drawParagraph(ITEMS_TOP + 22, 20, folderReadable ? lang.emptyFolder : lang.noCard);
  for (int i = menu->first; i < last; i++) {
    int top = ITEMS_TOP + (i - menu->first) * (height + ITEM_GAP);
    if (i == menu->selected) {
      u8g2_DrawRBox(&canvas, ITEM_MARGIN, top, width, height, 6);
      u8g2_SetDrawColor(&canvas, 0);  // the text is cut out of the box, which shows the background
    }
    drawCentered(top + (height + ITEM_TEXT_HEIGHT) / 2, itemText(i, width - 16).c_str());
    u8g2_SetDrawColor(&canvas, 1);
  }
  paintLayer(colors.accent);

  sendPixels();
}

// ---------- Videos ----------

bool isVideo(String name) {
  name.toLowerCase();
  return name.endsWith(".mjpeg") || name.endsWith(".mjpg");
}

// Shows a message under a title, with some details in a smaller font
void drawMessage(const String &title, const String &message, const String &details) {
  const Theme &colors = THEMES[theme];
  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  u8g2_SetFont(&canvas, u8g2_font_helvB18_tf);
  drawCentered(28, fitText(title, WIDTH - 2 * ITEM_MARGIN).c_str());
  u8g2_DrawHLine(&canvas, ITEM_MARGIN, 38, WIDTH - 2 * ITEM_MARGIN);
  u8g2_SetFont(&canvas, u8g2_font_helvB14_tf);
  int y = drawParagraph(60, 20, message);
  u8g2_SetFont(&canvas, u8g2_font_helvR12_tf);
  drawParagraph(y + 4, 16, details);
  paintLayer(colors.accent);
  sendPixels();
}

// Explains an error until a click. The details are in errorDetails.
void showError(const String &path, Reason reason) {
  drawMessage(path.substring(path.lastIndexOf('/') + 1), LANGUAGES[language].reasons[reason], errorDetails);
  while (nextClicks(1000) == 0) {}
}

// Decodes one image of a video into "pixels". Returns REASON_NONE if it worked.
Reason decodeFrame(uint8_t *data, size_t size, int *w, int *h) {
#if USE_ESP_JPEG
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  config.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;  // byte order expected by the screen
  jpeg_dec_handle_t decoder = nullptr;
  jpeg_error_t error = jpeg_dec_open(&config, &decoder);
  if (error != JPEG_ERR_OK) return jpegFailure(data, size, "open", error);

  jpeg_dec_io_t io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  io.outbuf = (uint8_t *)pixels;
  jpeg_dec_header_info_t info = {};
  Reason reason = REASON_NONE;
  error = jpeg_dec_parse_header(decoder, &io, &info);
  if (error != JPEG_ERR_OK) {
    reason = jpegFailure(data, size, "header", error);
  } else if (info.width > WIDTH || info.height > HEIGHT) {
    jpegFailure(data, size, "size", 0);
    reason = REASON_VIDEO_SIZE;
  } else {
    error = jpeg_dec_process(decoder, &io);
    if (error != JPEG_ERR_OK) reason = jpegFailure(data, size, "decode", error);
  }
  jpeg_dec_close(decoder);
  *w = info.width;
  *h = info.height;
  return reason;
#else
  static JpegDecoder decoder;
  decoder.begin(data, size);
  Reason reason = decoder.readHeader();
  if (reason == REASON_NONE && (decoder.info.width > WIDTH || decoder.info.height > HEIGHT)) reason = REASON_VIDEO_SIZE;
  if (reason == REASON_NONE) {
    uint16_t *out = pixels;
    const int width = decoder.info.width;
    reason = decoder.decode(false, [&](const uint8_t *rgb) {
      for (int x = 0; x < width; x++, rgb += 3) *out++ = toRgb565(rgb[0], rgb[1], rgb[2]);
    });
  }
  if (reason != REASON_NONE) errorDetails = describeFile(decoder.info, data, size) + ". Step: " + decoder.step;
  *w = decoder.info.width;
  *h = decoder.info.height;
  return reason;
#endif
}

// An MJPEG file is a series of JPEGs, each one starting with FF D8 and ending with FF D9
struct FrameReader {
  File file;
  uint8_t *buffer;  // VIDEO_BUFFER_SIZE bytes
  uint8_t *chunk;   // VIDEO_CHUNK_SIZE bytes
  size_t start = 0, end = 0;  // unread part of the buffer

  bool next(uint8_t **frame, size_t *size) {
    size_t scan = start;
    bool inFrame = false;
    while (true) {
      for (; scan + 1 < end; scan++) {
        if (buffer[scan] != 0xFF) continue;
        if (!inFrame && buffer[scan + 1] == 0xD8) {
          inFrame = true;
          start = scan;
        } else if (inFrame && buffer[scan + 1] == 0xD9) {
          *frame = buffer + start;
          *size = scan + 2 - start;
          start = scan + 2;
          return true;
        }
      }
      if (!inFrame) start = scan;
      memmove(buffer, buffer + start, end - start);
      scan -= start;
      end -= start;
      start = 0;
      if (end + VIDEO_CHUNK_SIZE > VIDEO_BUFFER_SIZE) return false;
      size_t n = file.read(chunk, VIDEO_CHUNK_SIZE);
      if (n == 0) return false;
      memcpy(buffer + end, chunk, n);
      end += n;
    }
  }
};

// Plays the frames until the end of the video or 3 clicks.
// Returns REASON_NONE, or the reason if nothing could be played.
Reason playFrames(FrameReader &reader) {
  std::fill(pixels, pixels + WIDTH * HEIGHT, 0);
  sendPixels();

  const int FRAME_MS = 1000 / VIDEO_FPS;
  uint8_t *data;
  size_t size;
  uint32_t shown = 0, startTime = millis(), pausedAt = 0;
  bool paused = false;

  for (uint32_t frame = 0; reader.next(&data, &size); frame++) {
    int32_t late;
    while (true) {
      int clicks = nextClicks(0);
      if (clicks == 3) return REASON_NONE;
      if (clicks == 1) {
        paused = !paused;
        if (paused) pausedAt = millis();
        else startTime += millis() - pausedAt;
      }
      late = millis() - (startTime + (uint32_t)((uint64_t)frame * 1000 / VIDEO_FPS));
      if (!paused && late >= 0) break;
      delay(1);
    }
    if (late > FRAME_MS) continue;  // skips this frame to catch up

    int w, h;
    Reason reason = decodeFrame(data, size, &w, &h);
    if (reason != REASON_NONE) {
      if (shown) continue;  // a single damaged frame does not stop the video
      return reason;
    }
    drawPixels((WIDTH - w) / 2, (HEIGHT - h) / 2, w, h);
    shown++;
  }
  if (shown) return REASON_NONE;
  errorDetails = String("File of ") + reader.file.size() / 1024 + " KB";
  return REASON_NO_FRAME;
}

void playVideo(const String &path) {
  FrameReader reader;
  reader.file = card.open(path);
  reader.buffer = (uint8_t *)heap_caps_malloc(VIDEO_BUFFER_SIZE, BIG_MEMORY);
  reader.chunk = (uint8_t *)heap_caps_malloc(VIDEO_CHUNK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

  Reason reason;
  if (!reader.file) {
    errorDetails = "Cannot open the file";
    reason = REASON_READ;
  } else if (!reader.buffer || !reader.chunk) {
    errorDetails = String("Free memory: ") + heap_caps_get_free_size(BIG_MEMORY) / 1024 + " KB" + MEMORY_HINT;
    reason = REASON_MEMORY;
  } else {
    reason = playFrames(reader);
  }

  heap_caps_free(reader.buffer);
  heap_caps_free(reader.chunk);
  reader.file.close();
  if (reason != REASON_NONE) showError(path, reason);
}

// ---------- Images ----------

bool isImage(String name) {
  name.toLowerCase();
  return name.endsWith(".jpg") || name.endsWith(".jpeg");
}

// Shows an image until 2 clicks (or 3, which go back everywhere else)
void showImage(const String &path) {
  drawMessage(path.substring(path.lastIndexOf('/') + 1), LANGUAGES[language].loading, "");

  std::fill(pixels, pixels + WIDTH * HEIGHT, 0);  // black around the image
  File file = card.open(path);
  Reason reason = decodeImage(file, pixels, WIDTH, HEIGHT);
  if (reason != REASON_NONE) {
    showError(path, reason);
    return;
  }
  sendPixels();
  while (nextClicks(1000) < 2) {}
}

// ---------- Books ----------

bool isEpub(String name) {
  name.toLowerCase();
  return name.endsWith(".epub");
}

bool isBook(String name) {
  name.toLowerCase();
  return name.endsWith(".txt") || isEpub(name);
}

// Replaces the characters that the current font doesn't have with "?"
String showableText(const std::string &text) {
  std::string result;
  const uint8_t *in = (const uint8_t *)text.data(), *end = in + text.size();
  while (in < end) {
    uint32_t c = 0;
    size_t length = readUtf8(in, end, &c);
    if (length == 0) break;  // a very long word that was cut
    if (c <= 0xFFFF && u8g2_IsGlyph(&canvas, c)) result.append((const char *)in, length);
    else result += '?';
    in += length;
  }
  return result.c_str();
}

// Estimates the charge of the battery from its voltage
int batteryPercent(int mv) {
  if (mv <= BATTERY_CURVE[0]) return 0;
  for (int i = 1; i < BATTERY_CURVE_COUNT; i++) {
    int low = BATTERY_CURVE[i - 1], high = BATTERY_CURVE[i];
    if (mv < high) return 5 * (i - 1) + 5 * (mv - low) / (high - low);
  }
  return 100;
}

// Measures the battery. Returns nullptr if it worked, otherwise a summary of the problem.
const char *readBattery(int *percent) {
  const int SAMPLES = 16;  // averaged, as a single measurement is not very stable
  int raw = analogRead(BATTERY_PIN);
  int sum = 0;
  for (int i = 0; i < SAMPLES; i++) sum += analogReadMilliVolts(BATTERY_PIN);
  // These functions return 0 when they fail, just like without any voltage
  bool failed = perimanGetPinBusType(BATTERY_PIN) != ESP32_BUS_TYPE_ADC_ONESHOT || (sum == 0 && raw > 100);
  if (failed) return "can't read battery status";

  int mv = sum * BATTERY_DIVIDER / SAMPLES;
  if (mv < BATTERY_MIN_MV) return "no battery";
  if (mv > BATTERY_MAX_MV) return "battery voltage too high";
  *percent = batteryPercent(mv);
  return nullptr;
}

// Returns the text of the battery bar and sets its value, which is 0 if there is a problem
String batteryText(int *percent) {
  static bool measured = false;
  static uint32_t lastMeasure = 0;
  static int lastPercent = 0;
  static const char *problem = nullptr;
  if (!measured || millis() - lastMeasure >= BATTERY_PERIOD_MS) {
    problem = readBattery(&lastPercent);
    lastMeasure = millis();
    measured = true;
  }
  *percent = problem ? 0 : lastPercent;
  return problem ? String(problem) : String("battery : ") + lastPercent + "%";
}

// Draws the current progress bar at the bottom of the canvas. The text is inverted where the bar is filled.
void drawProgressBar() {
  if (progressBar == 0) return;
  const int width = WIDTH - 2 * ITEM_MARGIN;
  const int top = HEIGHT - ITEM_MARGIN - PROGRESS_HEIGHT;
  int percent = PROGRESS_PERCENT;
  String text;
  if (progressBar == SPEED_BAR) {
    percent = 100 * (WORDS_PER_MINUTE - MIN_WORDS_PER_MINUTE) / (MAX_WORDS_PER_MINUTE - MIN_WORDS_PER_MINUTE);
    text = String("reading speed : ") + WORDS_PER_MINUTE + " wpm";
  } else if (progressBar == CHAPTER_BAR) {
    percent = bookChapterCount > 0 ? 100 * bookChapter / bookChapterCount : 0;
    text = String("chapter : ") + bookChapter + "/" + bookChapterCount;
  } else if (progressBar == BATTERY_BAR) {
    text = batteryText(&percent);
  } else {
    text = String("progress bar mock ") + progressBar + ": " + percent + "%";
  }
  u8g2_DrawFrame(&canvas, ITEM_MARGIN, top, width, PROGRESS_HEIGHT);
  int filled = width * percent / 100;
  if (filled > 0) u8g2_DrawBox(&canvas, ITEM_MARGIN, top, filled, PROGRESS_HEIGHT);
  u8g2_SetFont(&canvas, u8g2_font_helvB12_tf);
  u8g2_SetDrawColor(&canvas, 2);  // XOR: each pixel of the text inverts what is behind it
  drawCentered(top + (PROGRESS_HEIGHT + 12) / 2, text.c_str());
  u8g2_SetDrawColor(&canvas, 1);
}

// Shows a word in the middle of the screen, with the largest font that fits
void drawWord(const std::string &text) {
  // The "_te" fonts have more accented letters than the "_tf" ones
  static const uint8_t *const FONTS[] = {u8g2_font_helvB24_te, u8g2_font_helvB18_te, u8g2_font_helvB14_te};
  const int maxWidth = WIDTH - 2 * ITEM_MARGIN;
  const Theme &colors = THEMES[theme];
  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  String shown;
  for (const uint8_t *font : FONTS) {
    u8g2_SetFont(&canvas, font);
    shown = showableText(text);
    if (u8g2_GetUTF8Width(&canvas, shown.c_str()) <= maxWidth) break;
  }
  // Same baseline for all the words, whatever their letters
  drawCentered(HEIGHT / 2 + 12, fitText(shown, maxWidth).c_str());
  drawProgressBar();
  paintLayer(colors.accent);
  sendPixels();
}

// How long a word is shown, in ms:
// 60000 / WORDS_PER_MINUTE, + 5% per character after the 5th, x2 after . ! ? and x1.5 after , ; :
uint32_t wordDuration(const std::string &word) {
  uint32_t length = 0;  // in characters, as an accented letter takes several bytes
  for (char c : word) {
    if ((c & 0xC0) != 0x80 && c != ' ') length++;  // no space, as in "Hello !"
  }
  uint32_t twentieths = 20 + (length > 5 ? length - 5 : 0);

  uint32_t halves = 2;
  char last = word.empty() ? ' ' : word.back();
  if (last == '.' || last == '!' || last == '?') halves = 4;
  else if (last == ',' || last == ';' || last == ':') halves = 3;

  // Whole numbers only, divided once at the end, so that the result is exactly rounded down
  return 60000 * twentieths * halves / (WORDS_PER_MINUTE * 20 * 2);
}

// Shows a book word by word, until its end or 3 clicks
void readBook(const String &path) {
  drawMessage(path.substring(path.lastIndexOf('/') + 1), LANGUAGES[language].loading, "");

  File file = card.open(path);
  if (!file) {
    errorDetails = "Cannot open the file";
    showError(path, REASON_READ);
    return;
  }

  Book book;
  Reason reason = book.open(file, isEpub(path));
  if (reason == REASON_NONE) {
    std::string current, next;
    bool found = book.nextWord(current);
    if (!found && book.error == REASON_NONE) {
      errorDetails = String("File of ") + file.size() + " bytes";
      reason = REASON_NO_TEXT;
    }
    while (found) {
      bookChapter = book.getChapter();  // before nextWord(), which can go to the next chapter
      bookChapterCount = book.getChapterCount();
      drawWord(current);
      uint32_t start = millis(), duration = wordDuration(current);
      found = book.nextWord(next);  // during the display, as a new chapter takes some time to load
      while (true) {
        uint32_t elapsed = millis() - start;
        int clicks = nextClicks(elapsed < duration ? duration - elapsed : 0);
        if (clicks == 3) return;
        if (clicks == 2) {
          progressBar = (progressBar + 1) % PROGRESS_BAR_COUNT;
          drawWord(current);
        }
        if (millis() - start >= duration) break;
      }
      current.swap(next);
    }
    if (book.error != REASON_NONE) reason = book.error;
  }
  if (reason != REASON_NONE) showError(path, reason);
}

// ---------- SD card ----------

// Shows the content of a folder: first its subfolders, then its files, in alphabetical order.
// The entry called "selectedName" is selected if there is one, otherwise the first entry.
void openFolder(const String &path, const String &selectedName) {
  entries.clear();
  currentFolder = path;
  File folder = card.open(path);
  folderReadable = folder && folder.isDirectory();
  if (folderReadable) {
    bool isFolder = false;
    for (String file = folder.getNextFileName(&isFolder); file.length() > 0; file = folder.getNextFileName(&isFolder)) {
      String name = file.substring(file.lastIndexOf('/') + 1);
      if (name.startsWith(".") || name == "System Volume Information") continue;  // hidden files
      entries.push_back({name, isFolder});
    }
  }
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.isFolder != b.isFolder) return a.isFolder;
    return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
  });

  browseMenu = {(int)entries.size(), 0, 0};
  for (int i = 0; i < browseMenu.count; i++) {
    if (entries[i].name == selectedName) browseMenu.selected = i;
  }
  menu = &browseMenu;
  drawMenu();
}

void openSelectedEntry() {
  if (browseMenu.count == 0) return;
  Entry entry = entries[browseMenu.selected];  // a copy, as openFolder() empties the list
  String path = currentFolder + (currentFolder == "/" ? "" : "/") + entry.name;
  if (entry.isFolder) {
    openFolder(path, "");
  } else if (isVideo(entry.name)) {
    playVideo(path);
    drawMenu();
  } else if (isImage(entry.name)) {
    showImage(path);
    drawMenu();
  } else if (isBook(entry.name)) {
    readBook(path);
    drawMenu();
  }
  // TODO: the other files do nothing for now
}

// Opens the folder that contains the current one, which gets selected
void openParentFolder() {
  int slash = currentFolder.lastIndexOf('/');
  String name = currentFolder.substring(slash + 1);
  openFolder(slash == 0 ? String("/") : currentFolder.substring(0, slash), name);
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

// Watches the button all the time, so that no click is missed while a video plays
void clickTask(void *) {
  while (true) {
    int clicks = readClicks(digitalRead(BUTTON) == LOW, millis());
    if (clicks) xQueueSend(clickQueue, &clicks, 0);
    delay(5);
  }
}

// Returns the number of clicks of the next series, or 0 if there is none within "waitMs"
int nextClicks(uint32_t waitMs) {
  int clicks = 0;
  xQueueReceive(clickQueue, &clicks, pdMS_TO_TICKS(waitMs));
  return clicks;
}

// 1 click: selection down, back to the first item after the last one
void onSingleClick() {
  if (menu->count == 0) return;  // empty folder
  menu->selected = (menu->selected + 1) % menu->count;
  drawMenu();
}

// 2 clicks: open or apply the selected item
void onDoubleClick() {
  if (menu == &mainMenu && mainMenu.selected == MAIN_BROWSE) {
    mountCard();
    openFolder("/", "");
  } else if (menu == &browseMenu) {
    openSelectedEntry();
  } else if (menu == &mainMenu && mainMenu.selected == MAIN_GAMES) {
    gamesMenu.selected = 0;
    menu = &gamesMenu;
    drawMenu();
  } else if (menu == &mainMenu && mainMenu.selected == MAIN_OPTIONS) {
    optionsMenu.selected = 0;
    menu = &optionsMenu;
    drawMenu();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_REVERSE) {
    screenReversed = !screenReversed;
    applyRotation();
    drawMenu();
    saveSettings();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_BRIGHTNESS) {
    brightnessLevel = (brightnessLevel + 1) % BRIGHTNESS_COUNT;  // back to the minimum after the maximum
    applyBrightness();
    drawMenu();
    saveSettings();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_LANGUAGE) {
    language = (language + 1) % LANGUAGE_COUNT;
    drawMenu();
    saveSettings();
  } else if (menu == &optionsMenu && optionsMenu.selected == OPTIONS_THEME) {
    theme = (theme + 1) % THEME_COUNT;
    drawMenu();
    saveSettings();
  }
  // TODO: Shutdown and the games do nothing for now
}

// 3 clicks: back to the parent folder, or to the main menu
void onTripleClick() {
  if (menu == &mainMenu) return;
  if (menu == &browseMenu && folderReadable && currentFolder != "/") {
    openParentFolder();
    return;
  }
  menu = &mainMenu;
  drawMenu();
}

// ---------- Main ----------

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON, INPUT_PULLUP);
  prepareCard();
  loadSettings();
  initScreen();
  drawMenu();
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  applyBrightness();

  clickQueue = xQueueCreate(8, sizeof(int));
  if (!clickQueue || xTaskCreatePinnedToCore(clickTask, "clicks", 3072, nullptr, 2, nullptr, 0) != pdPASS) {
    Serial.println("Cannot watch the button");
    abort();
  }
}

void loop() {
  switch (nextClicks(100)) {
    case 1: onSingleClick(); break;
    case 2: onDoubleClick(); break;
    case 3: onTripleClick(); break;
  }
}