// RSVP e-reader for the Waveshare ESP32-C6-Touch-LCD-1.47 (172x320 screen, used in landscape)
//
// Arduino IDE board: "ESP32C6 Dev Module", with these settings in the Tools menu:
//                    USB CDC On Boot "Enabled", Flash Size "8MB", Partition Scheme "8M with spiffs (3MB APP/1.5MB SPIFFS)"
// Library          : U8g2 (only used for its fonts and drawing functions)
//
// Touch screen: swipe down = next item, swipe up = previous item, swipe right = open or apply the selected item, swipe left = back
// While a video plays: swipe down = pause / resume, swipe left = back to the folder
//
// Videos: .mjpeg or .mjpg files, 320x172 at most, no sound
// Images: .jpg or .jpeg files, swipe left or right = back to the folder
// Books : .txt or .epub files, shown one word at a time,
//         swipe right = next progress bar, swipe left = back to the folder
// Games : swipes to play, BOOT button = back to the menu

#include <Preferences.h>
#include <U8g2lib.h>
#include <algorithm>
#include <vector>
#include "esp32-hal-periman.h"
#include "board.h"
#include "book_reader.h"
#include "game_2048.h"
#include "game_blackjack.h"
#include "game_breakbrick.h"
#include "game_chess.h"
#include "game_connect4.h"
#include "game_flappy.h"
#include "game_frogger.h"
#include "game_maze.h"
#include "game_pacman.h"
#include "game_pinball.h"
#include "game_pong.h"
#include "game_snake.h"
#include "game_spaceinvader.h"
#include "game_tetris.h"
#include "image_decoder.h"

const int WIDTH = 320;
const int HEIGHT = 172;
const size_t SCREEN_SIZE = WIDTH * HEIGHT * sizeof(uint16_t);

// Swipes
enum Swipe { SWIPE_NONE, SWIPE_DOWN, SWIPE_UP, SWIPE_RIGHT, SWIPE_LEFT };
const int SWIPE_DISTANCE = 40;          // pixels the finger must move, about 4 mm
const uint32_t TOUCH_RELEASE_MS = 150;  // without news from the touch screen, the finger is considered lifted

// Videos
const int VIDEO_FPS = 20;  // must match the fps= value given to ffmpeg, as .mjpeg files don't contain it
const size_t VIDEO_BUFFER_SIZE = 96 * 1024;  // limits the size of a frame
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
const char *const GAMES[] = {"2048", "Blackjack", "Break-brick", "Chess", "Connect 4", "Flappy Bird", "Frogger", "Maze", "Pacman", "Pinball", "Pong", "Snake", "Space Invader", "Tetris"};
const int GAME_COUNT = sizeof(GAMES) / sizeof(GAMES[0]);
const int GAME_2048 = 0, GAME_BLACKJACK = 1, GAME_BREAKBRICK = 2, GAME_CHESS = 3, GAME_CONNECT4 = 4, GAME_FLAPPY = 5, GAME_MOLE = 6, GAME_MAZE = 7, GAME_PAINT = 8, GAME_PINBALL = 9, GAME_RALLY = 10, GAME_SNAKE = 11, GAME_STARFALL = 12, GAME_STONES = 13;  // positions in GAMES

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
  const char *score, *bestScore, *gameOver, *gameWon, *playAgain, *exitGame;
  const char *you, *computer, *gameDraw, *check;
  const char *chips, *bet, *dealer, *handLost;
  const char *seconds;
  const char *betHelp[2], *cardHelp[3];
  const char *reasons[REASON_COUNT];
};

const Language LANGUAGES[] = {
  {"EN", ": ", "True", "False",
   "Main menu", {"Browse files", "Games", "Options", "Shutdown"},
   "Options", {"Reverse screen", "Brightness", "Language", "Theme"},
   {"Dark", "Light", "Matrix", "Pastel", "Sepia", "Red", "Blue", "Amber"},
   "No readable SD card. Insert a card formatted as FAT32 (not exFAT), then open this menu again.", "Empty folder",
   "Loading...",
   "Score", "Best", "Game over", "You win!", "Swipe: new game", "BOOT: exit",
   "You", "Computer", "Draw", "Check!",
   "Chips", "Bet", "Dealer", "You lose",
   "Seconds",
   {"Left / right: bet", "Up: deal"}, {"Right: card", "Left: stand", "Up: double"},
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
   "Score", "Record", "Perdu !", "Gagné !", "Glisser : rejouer", "BOOT : quitter",
   "Vous", "Ordinateur", "Égalité", "Échec !",
   "Jetons", "Mise", "Banque", "Perdu !",
   "Secondes",
   {"Gauche / droite : mise", "Haut : jouer"}, {"Droite : carte", "Gauche : rester", "Haut : doubler"},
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
   "Puntos", "Récord", "Fin del juego", "¡Has ganado!", "Deslizar: otra vez", "BOOT: salir",
   "Tú", "Ordenador", "Empate", "¡Jaque!",
   "Fichas", "Apuesta", "Banca", "Has perdido",
   "Segundos",
   {"Izq. / der.: apuesta", "Arriba: jugar"}, {"Derecha: carta", "Izquierda: plantarse", "Arriba: doblar"},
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
QueueHandle_t swipeQueue;  // filled by swipeTask()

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

  pixels = (uint16_t *)heap_caps_calloc(1, SCREEN_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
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

// Explains an error until a swipe. The details are in errorDetails.
void showError(const String &path, Reason reason) {
  drawMessage(path.substring(path.lastIndexOf('/') + 1), LANGUAGES[language].reasons[reason], errorDetails);
  while (nextSwipe(1000) == SWIPE_NONE) {}
}

// Decodes one image of a video into "pixels". Returns REASON_NONE if it worked.
Reason decodeFrame(uint8_t *data, size_t size, int *w, int *h) {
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

// Plays the frames until the end of the video or a swipe left.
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
      Swipe swipe = nextSwipe(0);
      if (swipe == SWIPE_LEFT) return REASON_NONE;
      if (swipe == SWIPE_DOWN) {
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
  reader.buffer = (uint8_t *)heap_caps_malloc(VIDEO_BUFFER_SIZE, MALLOC_CAP_8BIT);
  reader.chunk = (uint8_t *)heap_caps_malloc(VIDEO_CHUNK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

  Reason reason;
  if (!reader.file) {
    errorDetails = "Cannot open the file";
    reason = REASON_READ;
  } else if (!reader.buffer || !reader.chunk) {
    errorDetails = String("Free memory: ") + ESP.getFreeHeap() / 1024 + " KB";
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

// Shows an image until a swipe left or right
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
  while (true) {
    Swipe swipe = nextSwipe(1000);
    if (swipe == SWIPE_LEFT || swipe == SWIPE_RIGHT) return;
  }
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

// Shows a book word by word, until its end or a swipe left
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
        Swipe swipe = nextSwipe(elapsed < duration ? duration - elapsed : 0);
        if (swipe == SWIPE_LEFT) return;
        if (swipe == SWIPE_RIGHT) {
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

// ---------- Games ----------

bool isBootPressed() {
  return digitalRead(BOOT_BUTTON) == LOW;
}

// Color between two others: 0% = "from", 100% = "to"
uint32_t mixColors(uint32_t from, uint32_t to, int percent) {
  uint32_t result = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    int a = from >> shift & 0xFF, b = to >> shift & 0xFF;
    result |= (uint32_t)(a + (b - a) * percent / 100) << shift;
  }
  return result;
}

// Fills a square with slightly rounded corners, directly in "pixels"
void fillTile(int left, int top, int size, uint32_t rgb) {
  static const int CORNER[] = {3, 1, 1};  // pixels removed from the first and last rows
  uint16_t color = toScreenColor(rgb);
  for (int y = 0; y < size; y++) {
    int edge = min(y, size - 1 - y);
    int cut = edge < 3 ? CORNER[edge] : 0;
    uint16_t *row = pixels + (top + y) * WIDTH + left;
    std::fill(row + cut, row + size - cut, color);
  }
}

// The board of a game is a square on the right of the screen
const int GAME_BOARD = 156;
const int GAME_LEFT = WIDTH - ITEM_MARGIN - GAME_BOARD, GAME_TOP = (HEIGHT - GAME_BOARD) / 2;
const uint32_t RESTART_DELAY_MS = 1000;  // so that a swipe too many doesn't hide the end of a game

// Draws the texts on the left of the board: two numbers with their labels, then the status.
// "over" shows how to play again.
void drawGameSide(const char *title, const char *label1, uint32_t number1, const char *label2, uint32_t number2,
                  const char *status, bool over) {
  const Language &lang = LANGUAGES[language];
  auto drawSide = [&](int y, const uint8_t *font, const String &text) {
    const int width = GAME_LEFT - 2 * ITEM_MARGIN;
    u8g2_SetFont(&canvas, font);
    String shown = fitText(text, width);
    u8g2_DrawUTF8(&canvas, ITEM_MARGIN + (width - u8g2_GetUTF8Width(&canvas, shown.c_str())) / 2, y, shown.c_str());
  };
  // Smaller if the title is too long
  u8g2_SetFont(&canvas, u8g2_font_helvB18_tf);
  const bool titleFits = u8g2_GetUTF8Width(&canvas, title) <= GAME_LEFT - 2 * ITEM_MARGIN;
  drawSide(28, titleFits ? u8g2_font_helvB18_tf : u8g2_font_helvB14_tf, title);
  drawSide(47, u8g2_font_helvR12_tf, label1);
  drawSide(64, u8g2_font_helvB14_tf, String(number1));
  drawSide(83, u8g2_font_helvR12_tf, label2);
  drawSide(100, u8g2_font_helvB14_tf, String(number2));
  drawSide(124, u8g2_font_helvB14_tf, status);
  if (over) drawSide(142, u8g2_font_helvR10_tf, lang.playAgain);
  drawSide(158, u8g2_font_helvR10_tf, lang.exitGame);
}

// (1, 0) = right, (0, 1) = down
void swipeDirection(Swipe swipe, int *dx, int *dy) {
  *dx = swipe == SWIPE_RIGHT ? 1 : swipe == SWIPE_LEFT ? -1 : 0;
  *dy = swipe == SWIPE_DOWN ? 1 : swipe == SWIPE_UP ? -1 : 0;
}

// The best scores are kept with the settings
uint32_t loadBest(const char *key) {
  if (!preferences.begin(SETTINGS_NAME, false)) return 0;
  uint32_t best = preferences.getUInt(key, 0);
  preferences.end();
  return best;
}

void saveBest(const char *key, uint32_t best) {
  bool saved = preferences.begin(SETTINGS_NAME, false);
  if (saved) {
    saved = preferences.putUInt(key, best) > 0;
    preferences.end();
  }
  if (!saved) Serial.println("Cannot save the best score");
}

// ---------- 2048 ----------

void draw2048(const Game2048 &game, uint32_t best, bool over) {
  static const uint8_t *const FONTS[] = {u8g2_font_helvB18_tf, u8g2_font_helvB14_tf, u8g2_font_helvB10_tf, u8g2_font_helvB08_tf};
  const int TILE = 36, GAP = 4;
  static_assert(Game2048::SIZE * (TILE + GAP) - GAP == GAME_BOARD);
  const int DARK_TILES = 3;  // 2, 4 and 8 are close to the background, the others to the color of the text
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);

  // The numbers have two colors, so they are drawn in two layers
  for (bool dark : {false, true}) {
    for (int row = 0; row < Game2048::SIZE; row++) {
      for (int column = 0; column < Game2048::SIZE; column++) {
        const int tile = game.cells[row][column];
        const int left = GAME_LEFT + column * (TILE + GAP), top = GAME_TOP + row * (TILE + GAP);
        if (tile == 0) {
          if (dark) fillTile(left, top, TILE, mixColors(colors.base, colors.surface, 40));
          continue;
        }
        if ((tile <= DARK_TILES) != dark) continue;
        int percent = dark ? (tile - 1) * 14 : min(100, 60 + (tile - DARK_TILES - 1) * 40 / 7);
        fillTile(left, top, TILE, mixColors(colors.surface, colors.accent, percent));

        String number((uint32_t)1 << tile);
        int width = 0;
        for (const uint8_t *font : FONTS) {
          u8g2_SetFont(&canvas, font);
          width = u8g2_GetUTF8Width(&canvas, number.c_str());
          if (width <= TILE - 4) break;
        }
        u8g2_DrawUTF8(&canvas, left + (TILE - width) / 2, top + (TILE + u8g2_GetAscent(&canvas)) / 2, number.c_str());
      }
    }
    if (!dark) paintLayer(colors.base);
  }

  // Same color as the numbers of the dark tiles
  drawGameSide(GAMES[GAME_2048], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : game.hasWon() ? lang.gameWon : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Adds a "2", or sometimes a "4", in a random empty cell
void addRandomTile(Game2048 &game) {
  game.addTile(random(game.emptyCount()), random(10) == 0 ? 2 : 1);
}

void start2048(Game2048 &game) {
  game = Game2048();
  addRandomTile(game);
  addRandomTile(game);
}

// Plays until the BOOT button is pressed. The game goes on after 2048.
void play2048() {
  const char *const BEST = "best2048";
  Game2048 game;
  uint32_t best = loadBest(BEST), savedBest = best;
  bool over = false;
  uint32_t overTime = 0;

  start2048(game);
  draw2048(game, best, over);
  while (!isBootPressed()) {
    Swipe swipe = nextSwipe(20);  // short, to notice the button
    if (swipe == SWIPE_NONE) continue;
    if (over) {
      if (millis() - overTime < RESTART_DELAY_MS) continue;
      start2048(game);
      over = false;
    } else {
      int dx, dy;
      swipeDirection(swipe, &dx, &dy);
      if (!game.move(dx, dy)) continue;
      addRandomTile(game);
      best = max(best, game.score);
      over = !game.canMove();
      overTime = millis();
    }
    draw2048(game, best, over);
    if (over && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Snake ----------

void drawSnake(const SnakeGame &game, uint32_t best, bool over) {
  const int CELL = GAME_BOARD / SnakeGame::SIZE;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillTile(GAME_LEFT, GAME_TOP, GAME_BOARD, mixColors(colors.base, colors.surface, 60));
  // Draws a square in the middle of a cell
  auto drawCell = [&](int cell, int size, uint32_t rgb) {
    const int margin = (CELL - size) / 2;
    fillTile(GAME_LEFT + cell % SnakeGame::SIZE * CELL + margin, GAME_TOP + cell / SnakeGame::SIZE * CELL + margin, size, rgb);
  };
  if (game.food >= 0) drawCell(game.food, CELL - 4, colors.accent);
  // The head is brighter than the body
  for (int i = game.length - 1; i >= 0; i--) {
    drawCell(game.body[i], CELL, i == 0 ? colors.accent : mixColors(colors.surface, colors.accent, 60));
  }

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_SNAKE], lang.score, game.score(), lang.bestScore, best,
               game.hasWon() ? lang.gameWon : over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

void startSnake(SnakeGame &game) {
  game = SnakeGame();
  game.placeFood(random(SnakeGame::CELLS - game.length));
}

// Plays until the BOOT button is pressed. The snake waits for a first swipe.
void playSnake() {
  const int SLOWEST_MS = 260, FASTEST_MS = 110;  // time between two moves
  const int FASTER_MS = 4;                       // removed each time the snake eats
  const char *const BEST = "bestSnake";
  enum { WAITING, RUNNING, OVER } state = WAITING;
  SnakeGame game;
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastMove = 0;

  startSnake(game);
  drawSnake(game, best, false);
  while (!isBootPressed()) {
    int dx, dy;
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (swipe == SWIPE_NONE) continue;
      if (state == WAITING) {
        swipeDirection(swipe, &dx, &dy);
        game.turn(dx, dy);
        state = RUNNING;
      } else if (millis() - lastMove >= RESTART_DELAY_MS) {
        startSnake(game);
        state = WAITING;
        drawSnake(game, best, false);
      }
      continue;
    }

    if (millis() - lastMove < (uint32_t)max(FASTEST_MS, SLOWEST_MS - FASTER_MS * game.score())) {
      delay(5);
      continue;
    }
    lastMove = millis();
    // One turn per move: the next swipes stay in the queue, so that two quick ones make a U-turn
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      swipeDirection(swipe, &dx, &dy);
      if (game.turn(dx, dy)) break;
    }
    SnakeGame::Result result = game.move();
    if (result == SnakeGame::ATE) {
      best = max(best, (uint32_t)game.score());
      if (!game.hasWon()) game.placeFood(random(SnakeGame::CELLS - game.length));
    }
    if (result == SnakeGame::DIED || game.hasWon()) state = OVER;
    drawSnake(game, best, state == OVER);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Connect 4 ----------

void fillDisc(int left, int top, int size, uint32_t rgb) {
  uint16_t color = toScreenColor(rgb);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      int dx = 2 * x - size + 1, dy = 2 * y - size + 1;  // twice the distance to the center
      if (dx * dx + dy * dy <= size * size) pixels[(top + y) * WIDTH + left + x] = color;
    }
  }
}

// "looseRow" is the position of a disc of the next player that is not placed yet:
// Connect4::ROWS = above the board, -1 = no such disc
void drawConnect4(const Connect4 &game, int looseColumn, int looseRow, const int *wins, bool over) {
  const int CELL = 22, DISC = 18, HOLE = 8;  // the discs of the computer have a hole
  const int left = GAME_LEFT + (GAME_BOARD - Connect4::COLUMNS * CELL) / 2;
  const int top = GAME_TOP + (GAME_BOARD - (Connect4::ROWS + 1) * CELL) / 2;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  for (int y = top + CELL; y < top + (Connect4::ROWS + 1) * CELL; y++) {
    uint16_t *row = pixels + y * WIDTH + left;
    std::fill(row, row + Connect4::COLUMNS * CELL, toScreenColor(colors.surface));
  }

  // At the end, the discs that are not in the winning line are darker
  const uint64_t line = game.winningCells(Connect4::HUMAN) | game.winningCells(Connect4::COMPUTER);
  for (int column = 0; column < Connect4::COLUMNS; column++) {
    for (int row = 0; row <= Connect4::ROWS; row++) {
      const int x = left + column * CELL + (CELL - DISC) / 2;
      const int y = top + (Connect4::ROWS - row) * CELL + (CELL - DISC) / 2;
      const uint64_t cell = Connect4::cellBit(column, row);
      int owner = -1;
      if (column == looseColumn && row == looseRow) owner = game.player;
      else if (game.discs[Connect4::HUMAN] & cell) owner = Connect4::HUMAN;
      else if (game.discs[Connect4::COMPUTER] & cell) owner = Connect4::COMPUTER;

      const bool dark = line && !(line & cell);
      if (owner < 0) fillDisc(x, y, DISC, colors.base);
      else fillDisc(x, y, DISC, dark ? mixColors(colors.surface, colors.accent, 45) : colors.accent);
      if (owner == Connect4::COMPUTER) fillDisc(x + (DISC - HOLE) / 2, y + (DISC - HOLE) / 2, HOLE, colors.surface);
    }
  }

  const char *status = "";
  if (over) status = game.hasWon(Connect4::HUMAN) ? lang.gameWon : line ? lang.gameOver : lang.gameDraw;
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_CONNECT4], lang.you, wins[Connect4::HUMAN], lang.computer, wins[Connect4::COMPUTER], status, over);
  paintLayer(colors.accent);
  sendPixels();
}

// Shows the disc of the next player falling, then places it. Returns false if the BOOT button was pressed.
bool dropDisc(Connect4 &game, int column, const int *wins) {
  const uint32_t STEP_MS = 50;
  const int landingRow = game.landingRow(column);
  for (int row = Connect4::ROWS; row > landingRow; row--) {
    uint32_t start = millis();
    drawConnect4(game, column, row, wins, false);
    do {
      if (isBootPressed()) return false;
      delay(5);
    } while (millis() - start < STEP_MS);
  }
  game.play(column);
  return true;
}

// Plays against the computer until the BOOT button is pressed. Each player starts in turn.
void playConnect4() {
  const int MIDDLE = Connect4::COLUMNS / 2;
  int wins[2] = {0, 0};
  int firstPlayer = Connect4::HUMAN;
  int selected = MIDDLE;
  bool over = false;
  uint32_t overTime = 0;
  Connect4 game(firstPlayer);

  drawConnect4(game, selected, Connect4::ROWS, wins, over);
  while (!isBootPressed()) {
    if (!over && game.player == Connect4::COMPUTER) {
      if (!dropDisc(game, game.chooseColumn(random(1000000)), wins)) return;
      xQueueReset(swipeQueue);  // forgets the swipes made before seeing this move
    } else {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (swipe == SWIPE_NONE) continue;
      if (over) {
        if (millis() - overTime < RESTART_DELAY_MS) continue;
        firstPlayer = 1 - firstPlayer;
        game = Connect4(firstPlayer);
        selected = MIDDLE;
        over = false;
      } else if (swipe == SWIPE_LEFT) {
        selected = (selected + Connect4::COLUMNS - 1) % Connect4::COLUMNS;
      } else if (swipe == SWIPE_RIGHT) {
        selected = (selected + 1) % Connect4::COLUMNS;
      } else if (swipe == SWIPE_DOWN && game.canPlay(selected)) {
        if (!dropDisc(game, selected, wins)) return;
      } else {
        continue;
      }
    }

    const int lastPlayer = 1 - game.player;
    const bool won = game.hasWon(lastPlayer);
    if (won || game.isFull()) {
      over = true;
      overTime = millis();
      if (won) wins[lastPlayer]++;
    }
    const bool humanPlays = !over && game.player == Connect4::HUMAN;
    drawConnect4(game, selected, humanPlays ? Connect4::ROWS : -1, wins, over);
  }
}

// ---------- Blackjack ----------

// Pictures of the suits. One bit for each pixel.
const int SUIT_SIZE = 9;
const uint16_t SUITS[Blackjack::SUITS][SUIT_SIZE] = {
  {0b000000000, 0b011000110, 0b111101111, 0b111111111, 0b111111111, 0b011111110, 0b001111100, 0b000111000, 0b000010000},  // hearts
  {0b000010000, 0b000111000, 0b001111100, 0b011111110, 0b111111111, 0b011111110, 0b001111100, 0b000111000, 0b000010000},  // diamonds
  {0b000111000, 0b001111100, 0b001111100, 0b010111010, 0b111010111, 0b111111111, 0b111010111, 0b000010000, 0b000111000},  // clubs
  {0b000010000, 0b000111000, 0b001111100, 0b011111110, 0b111111111, 0b111111111, 0b011010110, 0b000010000, 0b000111000},  // spades
};
const int CARD_WIDTH = 26, CARD_HEIGHT = 38;

// Draws the cards of a hand from left to right; many cards overlap. The ranks are drawn in the canvas, for paintLayer().
void drawHand(const Blackjack::Hand &hand, int top, bool hideSecond) {
  static const char *const RANKS[Blackjack::RANKS] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
  const Theme &colors = THEMES[theme];
  if (hand.count == 0) return;
  const int step = hand.count == 1 ? 0 : min(CARD_WIDTH + 3, (GAME_BOARD - 6 - CARD_WIDTH) / (hand.count - 1));
  int left = GAME_LEFT + (GAME_BOARD - CARD_WIDTH - step * (hand.count - 1)) / 2;
  u8g2_SetFont(&canvas, u8g2_font_helvB12_tf);
  for (int i = 0; i < hand.count; i++, left += step) {
    // The border separates the cards that overlap
    fillBox(left - 1, top - 1, CARD_WIDTH + 2, CARD_HEIGHT + 2, colors.base);
    fillBox(left, top, CARD_WIDTH, CARD_HEIGHT, colors.accent);
    if (hideSecond && i == 1) {
      fillBox(left + 3, top + 3, CARD_WIDTH - 6, CARD_HEIGHT - 6, mixColors(colors.surface, colors.accent, 40));
      continue;
    }
    u8g2_DrawUTF8(&canvas, left + 2, top + 16, RANKS[hand.cards[i] % Blackjack::RANKS]);
    const uint16_t *suit = SUITS[hand.cards[i] / Blackjack::RANKS];
    for (int y = 0; y < SUIT_SIZE; y++) {
      for (int x = 0; x < SUIT_SIZE; x++) {
        if (suit[y] >> (SUIT_SIZE - 1 - x) & 1) pixels[(top + 24 + y) * WIDTH + left + 2 + x] = toScreenColor(colors.base);
      }
    }
  }
}

void drawBlackjack(const Blackjack &game) {
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const bool hidden = game.state == Blackjack::PLAYING, finished = game.state == Blackjack::FINISHED;

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, GAME_BOARD, GAME_BOARD, colors.surface);
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawHand(game.dealer, GAME_TOP + 4, hidden);
  drawHand(game.player, GAME_TOP + GAME_BOARD - 4 - CARD_HEIGHT, false);
  paintLayer(colors.base);

  // The totals next to the cards, and what the swipes do between them
  auto drawLine = [&](int y, const uint8_t *font, const String &text) {
    u8g2_SetFont(&canvas, font);
    String shown = fitText(text, GAME_BOARD - 6);
    u8g2_DrawUTF8(&canvas, GAME_LEFT + (GAME_BOARD - u8g2_GetUTF8Width(&canvas, shown.c_str())) / 2, GAME_TOP + y, shown.c_str());
  };
  if (game.state == Blackjack::BETTING) {
    drawLine(76, u8g2_font_helvR10_tf, lang.betHelp[0]);
    drawLine(92, u8g2_font_helvR10_tf, lang.betHelp[1]);
  } else {
    Blackjack::Hand shown = game.dealer;
    if (hidden) shown.count = 1;
    drawLine(56, u8g2_font_helvB10_tf, String(lang.dealer) + lang.separator + shown.total());
    drawLine(109, u8g2_font_helvB10_tf, String(lang.you) + lang.separator + game.player.total());
  }
  if (game.state == Blackjack::PLAYING) {
    drawLine(70, u8g2_font_helvR08_tf, lang.cardHelp[0]);
    drawLine(82, u8g2_font_helvR08_tf, lang.cardHelp[1]);
    if (game.canDouble()) drawLine(94, u8g2_font_helvR08_tf, lang.cardHelp[2]);
  }

  const char *status = "";
  if (game.isBroke()) status = lang.gameOver;
  else if (finished && game.result == Blackjack::LOST) status = lang.handLost;
  else if (finished && game.result == Blackjack::DRAW) status = lang.gameDraw;
  else if (finished && game.result == Blackjack::WON) status = lang.gameWon;
  else if (finished) status = "Blackjack!";
  drawGameSide(GAMES[GAME_BLACKJACK], lang.chips, game.chips, lang.bet, game.bet, status, finished);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays against the dealer until the BOOT button is pressed. Swipe left or right to change the bet, up to deal;
// then right to take a card, left to stand, up to double. The chips are kept for the next time.
void playBlackjack() {
  const uint32_t DEALER_MS = 700;  // between two cards of the dealer
  const char *const CHIPS = "chips";
  const uint32_t savedChips = loadBest(CHIPS);
  // New chips the first time, or after losing them all
  Blackjack game(savedChips > 0 ? savedChips : Blackjack::START_CHIPS);
  uint32_t lastTime = 0;

  drawBlackjack(game);
  while (!isBootPressed()) {
    if (game.state == Blackjack::DEALER_TURN) {
      if (millis() - lastTime < DEALER_MS) {
        delay(5);
        continue;
      }
      game.playDealer();
      lastTime = millis();
      if (game.state == Blackjack::FINISHED) xQueueReset(swipeQueue);
      drawBlackjack(game);
      continue;
    }

    Swipe swipe = nextSwipe(20);  // short, to notice the button
    if (swipe == SWIPE_NONE) continue;
    if (game.state == Blackjack::FINISHED) {
      if (millis() - lastTime < RESTART_DELAY_MS) continue;
      if (game.isBroke()) game = Blackjack();
      else game.nextHand();
    } else if (game.state == Blackjack::BETTING) {
      if (swipe == SWIPE_LEFT) game.changeBet(-1);
      else if (swipe == SWIPE_RIGHT) game.changeBet(1);
      else if (swipe == SWIPE_UP) game.deal(esp_random());
    } else {
      if (swipe == SWIPE_RIGHT) game.takeCard();
      else if (swipe == SWIPE_LEFT) game.stand();
      else if (swipe == SWIPE_UP && game.canDouble()) game.doubleBet();
    }
    lastTime = millis();
    drawBlackjack(game);
  }
  // The bet of an unfinished hand is lost
  if ((uint32_t)game.chips != savedChips) saveBest(CHIPS, game.chips);
}

// ---------- Chess ----------

// Pictures of the pieces, in the order of Chess::Kind, without the empty square. One bit for each pixel.
const int PIECE_SIZE = 13;
const uint16_t PIECES[][PIECE_SIZE] = {
  {0b0000000000000, 0b0000000000000, 0b0000011100000, 0b0000111110000, 0b0000111110000,
   0b0000011100000, 0b0000111110000, 0b0000011100000, 0b0000011100000, 0b0000111110000,
   0b0001111111000, 0b0011111111100, 0b0011111111100},  // pawn
  {0b0000000000000, 0b0000010100000, 0b0000111110000, 0b0001111111000, 0b0011011111100,
   0b0111111111100, 0b0111101111100, 0b0011011111100, 0b0000111111100, 0b0001111111000,
   0b0001111111000, 0b0011111111100, 0b0011111111100},  // knight
  {0b0000001000000, 0b0000011100000, 0b0000111010000, 0b0001110111000, 0b0001101111000,
   0b0001111111000, 0b0000111110000, 0b0000011100000, 0b0000111110000, 0b0000011100000,
   0b0000111110000, 0b0011111111100, 0b0011111111100},  // bishop
  {0b0000000000000, 0b0011011101100, 0b0011011101100, 0b0011111111100, 0b0001111111000,
   0b0000111110000, 0b0000111110000, 0b0000111110000, 0b0000111110000, 0b0000111110000,
   0b0001111111000, 0b0011111111100, 0b0011111111100},  // rook
  {0b0100001000010, 0b0100011100010, 0b0110011100110, 0b0110111110110, 0b0011111111100,
   0b0011111111100, 0b0001111111000, 0b0000111110000, 0b0000111110000, 0b0000111110000,
   0b0001111111000, 0b0011111111100, 0b0011111111100},  // queen
  {0b0000001000000, 0b0000111110000, 0b0000001000000, 0b0011101011100, 0b0111111111110,
   0b0111111111110, 0b0111111111110, 0b0011111111100, 0b0001111111000, 0b0000111110000,
   0b0001111111000, 0b0011111111100, 0b0011111111100},  // king
};

// The pieces of the human are filled, those of the computer are hollow
void drawPiece(int left, int top, int kind, bool human) {
  const Theme &colors = THEMES[theme];
  const uint16_t body = toScreenColor(human ? colors.accent : colors.base);
  const uint16_t edge = toScreenColor(human ? colors.base : colors.accent);
  auto isInside = [&](int x, int y) {
    return x >= 0 && x < PIECE_SIZE && y >= 0 && y < PIECE_SIZE && (PIECES[kind - 1][y] >> (PIECE_SIZE - 1 - x) & 1);
  };
  for (int y = -1; y <= PIECE_SIZE; y++) {
    for (int x = -1; x <= PIECE_SIZE; x++) {
      uint16_t &pixel = pixels[(top + y) * WIDTH + left + x];
      if (isInside(x, y)) pixel = body;
      else if (isInside(x - 1, y) || isInside(x + 1, y) || isInside(x, y - 1) || isInside(x, y + 1)) pixel = edge;
    }
  }
}

// "selected" is the piece to move and "target" its destination, or -1. "choices" are the possible destinations.
// "last" is the last move, or nullptr.
void drawChess(const Chess &game, int selected, int target, uint64_t choices, const Chess::Move *last, const int *wins, bool over) {
  const int CELL = GAME_BOARD / Chess::SIZE, DOT = 6;
  const int left = GAME_LEFT + (GAME_BOARD - Chess::SIZE * CELL) / 2, top = GAME_TOP + (GAME_BOARD - Chess::SIZE * CELL) / 2;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  for (int square = 0; square < Chess::SQUARES; square++) {
    const int column = square % Chess::SIZE, row = square / Chess::SIZE;
    const int x = left + column * CELL, y = top + row * CELL;
    int percent = (column + row) % 2 == 0 ? 25 : 0;
    if (last && (square == last->from || square == last->to)) percent = 50;
    const uint32_t background = mixColors(colors.surface, colors.accent, percent);
    fillBox(x, y, CELL, CELL, background);
    if (square == selected || square == target) {
      // A frame, thicker for the destination
      const int frame = square == target ? 2 : 1;
      fillBox(x, y, CELL, CELL, colors.accent);
      fillBox(x + frame, y + frame, CELL - 2 * frame, CELL - 2 * frame, background);
    }
    const int kind = game.kindAt(square), margin = (CELL - PIECE_SIZE) / 2;
    if (kind != Chess::EMPTY) drawPiece(x + margin, y + margin, kind, game.belongsTo(square, Chess::HUMAN));
    else if (choices >> square & 1) fillDisc(x + (CELL - DOT) / 2, y + (CELL - DOT) / 2, DOT, colors.accent);
  }

  const char *status = game.isCheck() ? lang.check : "";
  if (over) status = !game.isCheck() || game.legalMoves().count > 0 ? lang.gameDraw : game.player == Chess::COMPUTER ? lang.gameWon : lang.gameOver;
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_CHESS], lang.you, wins[Chess::HUMAN], lang.computer, wins[Chess::COMPUTER], status, over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays against the computer until the BOOT button is pressed.
// Swipe left or right to choose a piece, up to take it, left or right to choose its destination, up to play, down to cancel.
void playChess() {
  const uint32_t THINKING_MS = 600;  // to see the move of the human before the answer
  const int FIRST_SQUARE = 6 * Chess::SIZE + 4;  // the pawn of the king
  int wins[2] = {0, 0};
  Chess game;
  Chess::Moves moves = game.legalMoves();
  Chess::Move last = {};
  bool hasLast = false, over = false;
  int selected = FIRST_SQUARE, target = -1;
  uint64_t choices = 0;  // destinations of the selected piece, once it is taken
  uint32_t lastTime = 0;

  auto draw = [&]() {
    const bool humanPlays = !over && game.player == Chess::HUMAN;
    drawChess(game, humanPlays ? selected : -1, target, choices, hasLast ? &last : nullptr, wins, over);
  };
  auto play = [&](Chess::Move move) {
    game.play(move);
    last = move;
    hasLast = true;
    target = -1;
    choices = 0;
    lastTime = millis();
    moves = game.legalMoves();
    over = moves.count == 0 || game.isDraw();
    if (moves.count == 0 && game.isCheck()) wins[1 - game.player]++;
  };
  // Squares of the pieces that can move, or destinations of the piece on the square "from"
  auto findSquares = [&](int from) {
    uint64_t squares = 0;
    for (int i = 0; i < moves.count; i++) {
      if (from < 0) squares |= (uint64_t)1 << moves.list[i].from;
      else if (moves.list[i].from == from) squares |= (uint64_t)1 << moves.list[i].to;
    }
    return squares;
  };

  draw();
  while (!isBootPressed()) {
    if (!over && game.player == Chess::COMPUTER) {
      if (millis() - lastTime < THINKING_MS) {
        delay(5);
        continue;
      }
      play(game.chooseMove(esp_random()));
      // The same piece stays selected if it can still move
      if (!over && !(findSquares(-1) >> selected & 1)) selected = Chess::nextSquare(findSquares(-1), selected, 1);
      xQueueReset(swipeQueue);  // forgets the swipes made before seeing this move
      draw();
      continue;
    }

    Swipe swipe = nextSwipe(20);  // short, to notice the button
    if (swipe == SWIPE_NONE) continue;
    if (over) {
      if (millis() - lastTime < RESTART_DELAY_MS) continue;
      game = Chess();
      moves = game.legalMoves();
      hasLast = over = false;
      selected = FIRST_SQUARE;
    } else if (swipe == SWIPE_LEFT || swipe == SWIPE_RIGHT) {
      const int side = swipe == SWIPE_LEFT ? -1 : 1;
      if (target < 0) selected = Chess::nextSquare(findSquares(-1), selected, side);
      else target = Chess::nextSquare(choices, target, side);
    } else if (swipe == SWIPE_DOWN) {
      target = -1;
      choices = 0;
    } else if (target < 0) {
      choices = findSquares(selected);
      target = Chess::nextSquare(choices, selected, 1);
    } else {
      const Chess::Move move = {(uint8_t)selected, (uint8_t)target};
      selected = target;
      play(move);
    }
    draw();
  }
}

// ---------- Break-brick ----------

// Fills a rectangle, directly in "pixels"
void fillBox(int left, int top, int width, int height, uint32_t rgb) {
  uint16_t color = toScreenColor(rgb);
  for (int y = top; y < top + height; y++) {
    uint16_t *row = pixels + y * WIDTH + left;
    std::fill(row, row + width, color);
  }
}

// Draws the lives in place of the status of a game: one disc for each
void drawLives(int lives, int maxLives) {
  const int LIFE = 10, LIFE_GAP = 6, LIFE_TOP = 113;
  const Theme &colors = THEMES[theme];
  const int left = (GAME_LEFT - maxLives * (LIFE + LIFE_GAP) + LIFE_GAP) / 2;
  for (int i = 0; i < maxLives; i++) {
    fillDisc(left + i * (LIFE + LIFE_GAP), LIFE_TOP, LIFE, i < lives ? colors.accent : colors.surface);
  }
}

void drawBreakBrick(const BreakBrick &game, uint32_t best) {
  static_assert(BreakBrick::SIZE == GAME_BOARD);
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const bool over = game.lives == 0;

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, GAME_BOARD, GAME_BOARD, mixColors(colors.base, colors.surface, 60));
  // The top rows are brighter
  for (int row = 0; row < BreakBrick::ROWS; row++) {
    const uint32_t rgb = mixColors(colors.surface, colors.accent, 90 - row * 15);
    for (int column = 0; column < BreakBrick::COLUMNS; column++) {
      if (!game.bricks[row][column]) continue;
      fillBox(GAME_LEFT + column * BreakBrick::BRICK_WIDTH + 1, GAME_TOP + BreakBrick::BRICKS_TOP + row * BreakBrick::BRICK_HEIGHT + 1,
              BreakBrick::BRICK_WIDTH - 2, BreakBrick::BRICK_HEIGHT - 2, rgb);
    }
  }
  fillBox(GAME_LEFT + game.paddle, GAME_TOP + BreakBrick::PADDLE_TOP, BreakBrick::PADDLE_WIDTH, BreakBrick::PADDLE_HEIGHT, colors.accent);
  fillDisc(GAME_LEFT + game.ballLeft(), GAME_TOP + game.ballTop(), BreakBrick::BALL, colors.accent);

  if (!over) drawLives(game.lives, BreakBrick::LIVES);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_BREAKBRICK], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Swipe left or right to move the paddle; the first swipe also launches the ball.
// A new wall, with a faster ball, replaces each destroyed one.
void playBreakBrick() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the ball jump
  const int SLOWEST = 80, FASTEST = 140, FASTER = 15;  // speed of the ball in pixels per second, FASTER is added for each wall
  const uint32_t LAUNCH_DELAY_MS = 500;  // so that a swipe too late doesn't launch the next ball
  const char *const BEST = "bestBrick";
  enum { WAITING, RUNNING, OVER } state = WAITING;
  BreakBrick game;
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = 0;
  uint32_t stopTime = millis() - LAUNCH_DELAY_MS;  // the first ball can be launched at once
  uint32_t progress = 0;                           // thousandths of a step not played yet

  drawBreakBrick(game, best);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (swipe == SWIPE_NONE) continue;
      if (state == OVER) {
        if (millis() - stopTime < RESTART_DELAY_MS) continue;
        game = BreakBrick();
        state = WAITING;
        drawBreakBrick(game, best);
      } else if ((swipe == SWIPE_LEFT || swipe == SWIPE_RIGHT) && millis() - stopTime >= LAUNCH_DELAY_MS) {
        const int side = swipe == SWIPE_LEFT ? -1 : 1;
        game.launch(side);
        game.movePaddle(side);
        progress = 0;
        lastFrame = millis();
        state = RUNNING;
      }
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      if (swipe == SWIPE_LEFT) game.movePaddle(-1);
      else if (swipe == SWIPE_RIGHT) game.movePaddle(1);
    }

    progress += min(elapsed, MAX_FRAME_MS) * min(FASTEST, SLOWEST + FASTER * game.wall);
    for (; progress >= 1000 && state == RUNNING; progress -= 1000) {
      if (game.step() == BreakBrick::MOVED) continue;
      state = game.lives == 0 ? OVER : WAITING;
      stopTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawBreakBrick(game, best);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Flappy Bird ----------

void drawFlappy(const FlappyBird &game, uint32_t best, bool over) {
  static_assert(FlappyBird::SIZE == GAME_BOARD);
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t pipeColor = mixColors(colors.surface, colors.accent, 45);

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, GAME_BOARD, GAME_BOARD, mixColors(colors.base, colors.surface, 60));
  for (const FlappyBird::Pipe &pipe : game.pipes) {
    // Only the part inside the board
    const int x = pipe.x / FlappyBird::UNIT;
    const int left = max(x, 0), right = min(x + FlappyBird::PIPE_WIDTH, GAME_BOARD);
    if (left >= right) continue;
    const int gapBottom = pipe.gapTop + FlappyBird::GAP;
    fillBox(GAME_LEFT + left, GAME_TOP, right - left, pipe.gapTop, pipeColor);
    fillBox(GAME_LEFT + left, GAME_TOP + gapBottom, right - left, GAME_BOARD - gapBottom, pipeColor);
  }

  // The bird: a disc with a beak and an eye
  const int birdLeft = GAME_LEFT + FlappyBird::BIRD_LEFT, birdTop = GAME_TOP + game.birdTop();
  fillDisc(birdLeft, birdTop, FlappyBird::BIRD, colors.accent);
  fillBox(birdLeft + FlappyBird::BIRD - 1, birdTop + 5, 4, 3, colors.accent);
  fillBox(birdLeft + 7, birdTop + 3, 2, 2, colors.base);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_FLAPPY], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Swipe up to push the bird up; it waits for a first swipe.
void playFlappy() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the bird jump
  const char *const BEST = "bestFlappy";
  enum { WAITING, RUNNING, OVER } state = WAITING;
  FlappyBird game(random(FlappyBird::GAP_POSITIONS));
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = 0, overTime = 0;
  uint32_t late = 0;  // time not played yet, in ms

  drawFlappy(game, best, false);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (swipe == SWIPE_NONE) continue;
      if (state == WAITING) {
        if (swipe != SWIPE_UP) continue;
        game.flap();
        late = 0;
        lastFrame = millis();
        state = RUNNING;
      } else if (millis() - overTime >= RESTART_DELAY_MS) {
        game = FlappyBird(random(FlappyBird::GAP_POSITIONS));
        state = WAITING;
        drawFlappy(game, best, false);
      }
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      if (swipe == SWIPE_UP) game.flap();
    }

    late += min(elapsed, MAX_FRAME_MS);
    for (; late >= FlappyBird::STEP_MS && state == RUNNING; late -= FlappyBird::STEP_MS) {
      if (game.step(random(FlappyBird::GAP_POSITIONS)) != FlappyBird::DIED) continue;
      state = OVER;
      overTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawFlappy(game, best, state == OVER);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Mole Rush ----------

void drawMole(const MoleRush &game, uint32_t best) {
  static_assert(MoleRush::SIZE <= GAME_BOARD);
  const int CELL = MoleRush::CELL, MOLE = MoleRush::MOLE;
  const int boardLeft = GAME_LEFT + (GAME_BOARD - MoleRush::SIZE) / 2, boardTop = GAME_TOP + (GAME_BOARD - MoleRush::SIZE) / 2;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const bool over = game.lives == 0;
  // Draws the part of a rectangle that is inside the board
  auto drawPart = [&](int x, int y, int width, int height, uint32_t rgb) {
    const int left = max(x, 0), right = min(x + width, MoleRush::SIZE);
    if (left < right) fillBox(boardLeft + left, boardTop + y, right - left, height, rgb);
  };

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  for (int row = 0; row < MoleRush::ROWS; row++) {
    const MoleRush::Lane &lane = game.lanes[row];
    const int y = (MoleRush::ROWS - 1 - row) * CELL;
    // The safe rows are brighter
    drawPart(0, y, MoleRush::SIZE, CELL, mixColors(colors.base, colors.surface, lane.count > 0 ? 40 : 100));
    for (int i = 0; i < lane.count; i++) {
      // A mower: its body, and its blades in front
      const int x = lane.mowerLeft(i), blades = 4;
      drawPart(x, y + 3, lane.length, CELL - 6, mixColors(colors.surface, colors.accent, 45));
      drawPart(lane.speed > 0 ? x + lane.length - blades : x, y + 1, blades, CELL - 2, mixColors(colors.surface, colors.accent, 70));
    }
  }

  // The mole, with its two eyes
  const int moleLeft = boardLeft + game.column * CELL + (CELL - MOLE) / 2;
  const int moleTop = boardTop + (MoleRush::ROWS - 1 - game.row) * CELL + (CELL - MOLE) / 2;
  fillDisc(moleLeft, moleTop, MOLE, colors.accent);
  fillBox(moleLeft + 3, moleTop + 4, 2, 2, colors.base);
  fillBox(moleLeft + MOLE - 5, moleTop + 4, 2, 2, colors.base);
  if (!over) drawLives(game.lives, MoleRush::LIVES);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_MOLE], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Each swipe moves the mole by one cell; the score is the distance upwards.
void playMole() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the mowers jump
  const uint32_t HIT_DELAY_MS = 700;  // to see what happened
  const char *const BEST = "bestMoleRun";
  enum { RUNNING, STOPPED, OVER } state = RUNNING;
  MoleRush game(esp_random());
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = millis(), stopTime = 0;
  uint32_t late = 0;  // time not played yet, in ms

  drawMole(game, best);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (state == STOPPED) {
        if (millis() - stopTime < HIT_DELAY_MS) continue;
        game.goToSafety();
      } else {
        if (swipe == SWIPE_NONE || millis() - stopTime < RESTART_DELAY_MS) continue;
        game = MoleRush(esp_random());
      }
      xQueueReset(swipeQueue);
      late = 0;
      lastFrame = millis();
      state = RUNNING;
      drawMole(game, best);
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    int dx, dy;
    swipeDirection(nextSwipe(0), &dx, &dy);  // no swipe = no movement
    game.hop(dx, dy);

    late += min(elapsed, MAX_FRAME_MS);
    for (; late >= MoleRush::STEP_MS && state == RUNNING; late -= MoleRush::STEP_MS) {
      if (game.step() != MoleRush::HIT) continue;
      state = game.lives == 0 ? OVER : STOPPED;
      stopTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawMole(game, best);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Paint Run ----------

void drawPaint(const PaintRun &game, uint32_t best) {
  const int CELL = PaintRun::CELL, MOVER = 10, BUCKET = 6;
  static_assert(PaintRun::SIZE * PaintRun::CELL == GAME_BOARD);
  const int BLINK_STEPS = 100;  // the sponges blink before they move again
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t paint = mixColors(colors.base, colors.accent, 35);
  const bool over = game.lives == 0;

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  for (int row = 0; row < PaintRun::SIZE; row++) {
    for (int column = 0; column < PaintRun::SIZE; column++) {
      const int left = GAME_LEFT + column * CELL, top = GAME_TOP + row * CELL;
      const PaintRun::Floor cell = game.cells[row][column];
      if (cell == PaintRun::WALL) fillBox(left, top, CELL, CELL, colors.surface);
      if (cell == PaintRun::PAINTED) fillBox(left, top, CELL, CELL, paint);
      if (cell == PaintRun::BUCKET) fillBox(left + (CELL - BUCKET) / 2, top + (CELL - BUCKET) / 2, BUCKET, BUCKET, colors.accent);
    }
  }

  const int margin = (CELL - MOVER) / 2;
  fillDisc(GAME_LEFT + game.drop.left() + margin, GAME_TOP + game.drop.top() + margin, MOVER, colors.accent);
  // The sponges are squares with four holes, darker when they are stopped
  const bool stopped = game.stopSteps > BLINK_STEPS || game.stopSteps / 10 % 2 == 1;
  for (int i = 0; i < game.spongeCount(); i++) {
    const int left = GAME_LEFT + game.sponges[i].left() + margin, top = GAME_TOP + game.sponges[i].top() + margin;
    fillTile(left, top, MOVER, stopped ? mixColors(colors.base, colors.accent, 60) : colors.accent);
    for (int hole = 0; hole < 4; hole++) fillBox(left + 2 + hole % 2 * 4, top + 2 + hole / 2 * 4, 2, 2, colors.base);
  }
  if (!over) drawLives(game.lives, PaintRun::LIVES);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_PAINT], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. A swipe gives the direction to take at the next crossing.
// The game waits for a swipe at the start, after each new maze and after each lost life.
void playPaint() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the sponges jump
  const uint32_t STOP_DELAY_MS = 700;  // to see what happened
  const char *const BEST = "bestPaint";
  enum { WAITING, RUNNING, STOPPED, OVER } state = WAITING;
  PaintRun game(esp_random());
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = 0, stopTime = 0;
  uint32_t late = 0;  // time not played yet, in ms

  drawPaint(game, best);
  while (!isBootPressed()) {
    int dx, dy;
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (state == STOPPED) {
        if (millis() - stopTime < STOP_DELAY_MS) continue;
        xQueueReset(swipeQueue);
        state = WAITING;
        // After a new maze, everyone is already at the start
        game.goToStart();
        drawPaint(game, best);
      } else if (swipe == SWIPE_NONE) {
        continue;
      } else if (state == WAITING) {
        swipeDirection(swipe, &dx, &dy);
        game.turn(dx, dy);
        late = 0;
        lastFrame = millis();
        state = RUNNING;
      } else if (millis() - stopTime >= RESTART_DELAY_MS) {
        game = PaintRun(esp_random());
        state = WAITING;
        drawPaint(game, best);
      }
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      swipeDirection(swipe, &dx, &dy);
      game.turn(dx, dy);
    }

    late += min(elapsed, MAX_FRAME_MS);
    for (; late >= PaintRun::STEP_MS && state == RUNNING; late -= PaintRun::STEP_MS) {
      if (game.step() == PaintRun::MOVED) continue;
      state = game.lives == 0 ? OVER : STOPPED;
      stopTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawPaint(game, best);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Pinball ----------

void drawPinball(const Pinball &game, uint32_t best) {
  static_assert(Pinball::SIZE == GAME_BOARD);
  const int SIZE = Pinball::SIZE;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t wall = mixColors(colors.surface, colors.accent, 25);
  const bool over = game.balls == 0;
  auto drawCircle = [&](int x, int y, int radius, uint32_t rgb) {
    fillDisc(GAME_LEFT + x - radius, GAME_TOP + y - radius, 2 * radius, rgb);
  };

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, SIZE, SIZE, mixColors(colors.base, colors.surface, 60));
  // The solid parts, column by column, on both sides
  for (int x = 0; x < Pinball::SLOPE_WIDTH; x++) {
    const int slope = Pinball::SLOPE_TOP + x * (Pinball::SLOPE_BOTTOM - Pinball::SLOPE_TOP) / Pinball::SLOPE_WIDTH;
    for (int left : {GAME_LEFT + x, GAME_LEFT + SIZE - 1 - x}) {
      if (x < Pinball::CORNER) fillBox(left, GAME_TOP, 1, Pinball::CORNER - x, wall);
      fillBox(left, GAME_TOP + slope, 1, SIZE - slope, wall);
    }
  }

  for (int i = 0; i < Pinball::LAMPS; i++) {
    drawCircle(Pinball::LAMP_X[i], Pinball::LAMP_Y, Pinball::LAMP_RADIUS, game.lamps[i] ? colors.accent : wall);
  }
  for (const Pinball::Bumper &bumper : Pinball::BUMPER) {
    drawCircle(bumper.x, bumper.y, bumper.radius, mixColors(colors.surface, colors.accent, 65));
    drawCircle(bumper.x, bumper.y, bumper.radius - 3, wall);
  }
  // The levers, as a line of discs
  for (Pinball::Side side : {Pinball::LEFT, Pinball::RIGHT}) {
    const int startX = side == Pinball::LEFT ? Pinball::LEVER_X : SIZE - Pinball::LEVER_X, startY = Pinball::LEVER_Y;
    const int endX = lroundf(game.leverEndX(side)), endY = lroundf(game.leverEndY(side));
    const int DISCS = 12;
    for (int i = 0; i <= DISCS; i++) {
      drawCircle(startX + (endX - startX) * i / DISCS, startY + (endY - startY) * i / DISCS, Pinball::LEVER_RADIUS, colors.accent);
    }
  }
  drawCircle(lroundf(game.x), lroundf(game.y), Pinball::BALL, colors.accent);
  if (!over) drawLives(game.balls, Pinball::BALLS);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_PINBALL], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Swipe left or right to raise the lever of this side.
// Any swipe drops the ball, which waits at the top.
void playPinball() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the ball jump
  const uint32_t STOP_DELAY_MS = 700;  // to see what happened
  const char *const BEST = "bestPinball";
  enum { WAITING, RUNNING, STOPPED, OVER } state = WAITING;
  Pinball game;
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = 0, stopTime = 0;
  uint32_t late = 0;  // time not played yet, in ms

  drawPinball(game, best);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (state == STOPPED) {
        if (millis() - stopTime < STOP_DELAY_MS) continue;
        xQueueReset(swipeQueue);
        game.resetBall();
        state = WAITING;
        drawPinball(game, best);
      } else if (swipe == SWIPE_NONE) {
        continue;
      } else if (state == WAITING) {
        const int sideSpeed = random(20, 60);
        game.launch(random(2) == 0 ? sideSpeed : -sideSpeed);
        late = 0;
        lastFrame = millis();
        state = RUNNING;
      } else if (millis() - stopTime >= RESTART_DELAY_MS) {
        game = Pinball();
        state = WAITING;
        drawPinball(game, best);
      }
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      if (swipe == SWIPE_LEFT) game.flip(Pinball::LEFT);
      else if (swipe == SWIPE_RIGHT) game.flip(Pinball::RIGHT);
    }

    late += min(elapsed, MAX_FRAME_MS);
    for (; late >= Pinball::STEP_MS && state == RUNNING; late -= Pinball::STEP_MS) {
      if (game.step() != Pinball::LOST_BALL) continue;
      state = game.balls == 0 ? OVER : STOPPED;
      stopTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawPinball(game, best);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Rally ----------

void drawRally(const Rally &game) {
  static_assert(Rally::SIZE == GAME_BOARD);
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const bool over = game.isOver();

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, Rally::SIZE, Rally::SIZE, mixColors(colors.base, colors.surface, 60));
  for (int player : {Rally::HUMAN, Rally::COMPUTER}) {
    // The computer is darker
    const uint32_t rgb = player == Rally::HUMAN ? colors.accent : mixColors(colors.surface, colors.accent, 60);
    const int fenceTop = player == Rally::HUMAN ? Rally::SIZE - Rally::BLOCK_HEIGHT : 0;
    for (int i = 0; i < Rally::BLOCKS; i++) {
      if (!game.fences[player][i]) continue;
      fillBox(GAME_LEFT + i * Rally::BLOCK_WIDTH + 1, GAME_TOP + fenceTop + 1, Rally::BLOCK_WIDTH - 2, Rally::BLOCK_HEIGHT - 2,
              mixColors(colors.surface, colors.accent, 40));
    }
    fillBox(GAME_LEFT + game.paddleLeft(player), GAME_TOP + Rally::PADDLE_TOP[player], Rally::PADDLE_WIDTH, Rally::PADDLE_HEIGHT, rgb);
  }
  fillDisc(GAME_LEFT + game.ballLeft(), GAME_TOP + game.ballTop(), Rally::BALL, colors.accent);

  const char *status = !over ? "" : game.hasWon(Rally::HUMAN) ? lang.gameWon : lang.gameOver;
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_RALLY], lang.you, game.points[Rally::HUMAN], lang.computer, game.points[Rally::COMPUTER], status, over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays against the computer until the BOOT button is pressed. Swipe left or right to move the paddle at the bottom.
// Each round waits for a swipe, which also moves the paddle.
void playRally() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the ball jump
  const uint32_t STOP_DELAY_MS = 700;  // to see what happened
  enum { WAITING, RUNNING, STOPPED, OVER } state = WAITING;
  Rally game(esp_random());
  uint32_t lastFrame = 0, stopTime = 0;
  uint32_t progress = 0;  // thousandths of a step not played yet
  auto movePaddle = [&](Swipe swipe) {
    if (swipe == SWIPE_LEFT) game.movePaddle(-1);
    else if (swipe == SWIPE_RIGHT) game.movePaddle(1);
  };

  drawRally(game);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (state == STOPPED) {
        if (millis() - stopTime < STOP_DELAY_MS) continue;
        xQueueReset(swipeQueue);
        game.startRound();
        state = WAITING;
        drawRally(game);
      } else if (swipe == SWIPE_NONE) {
        continue;
      } else if (state == WAITING) {
        movePaddle(swipe);
        progress = 0;
        lastFrame = millis();
        state = RUNNING;
      } else if (millis() - stopTime >= RESTART_DELAY_MS) {
        game = Rally(esp_random());
        state = WAITING;
        drawRally(game);
      }
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) movePaddle(swipe);

    progress += min(elapsed, MAX_FRAME_MS) * game.stepsPerSecond();
    for (; progress >= 1000 && state == RUNNING; progress -= 1000) {
      if (game.step() == Rally::MOVED) continue;
      state = game.isOver() ? OVER : STOPPED;
      stopTime = millis();
    }
    drawRally(game);
  }
}

// ---------- Starfall ----------

void drawStarfall(const Starfall &game, uint32_t best) {
  static_assert(Starfall::SIZE == GAME_BOARD);
  const int SIZE = Starfall::SIZE, UNIT = Starfall::UNIT;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t rock = mixColors(colors.surface, colors.accent, 55);
  const bool over = game.lives == 0;
  // Draws the part of a rectangle that is inside the board, as the objects come from above
  auto drawPart = [&](int x, int y, int width, int height, uint32_t rgb) {
    const int left = max(x, 0), right = min(x + width, SIZE), top = max(y, 0), bottom = min(y + height, SIZE);
    if (left < right && top < bottom) fillBox(GAME_LEFT + left, GAME_TOP + top, right - left, bottom - top, rgb);
  };
  auto drawRock = [&](int x, int y, int radius) {
    for (int dy = -radius; dy < radius; dy++) {
      int half = radius;
      while (half * half + dy * dy > radius * radius) half--;
      drawPart(x - half, y + dy, 2 * half, 1, rock);
    }
    // Its craters
    drawPart(x - radius / 2, y - radius / 2, radius / 3 + 1, radius / 3 + 1, colors.base);
    drawPart(x + radius / 4, y + radius / 4, radius / 3 + 1, radius / 3 + 1, colors.base);
  };

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  drawPart(0, 0, SIZE, SIZE, mixColors(colors.base, colors.surface, 60));
  drawPart(0, Starfall::GROUND, SIZE, SIZE - Starfall::GROUND, rock);
  for (const Starfall::Shot &shot : game.shots) {
    if (shot.active) drawPart(shot.x - Starfall::SHOT_WIDTH / 2, shot.y / UNIT, Starfall::SHOT_WIDTH, Starfall::SHOT_HEIGHT, colors.accent);
  }
  for (const Starfall::Falling &object : game.falling) {
    const int x = object.x / UNIT, y = object.y / UNIT;
    if (object.kind == Starfall::STAR) {
      // A cross with a square in the middle
      drawPart(x - 5, y - 1, 10, 2, colors.accent);
      drawPart(x - 1, y - 5, 2, 10, colors.accent);
      drawPart(x - 3, y - 3, 6, 6, colors.accent);
    } else if (object.kind != Starfall::NONE) {
      drawRock(x, y, Starfall::RADIUS[object.kind]);
    }
  }
  // The cannon, with two more barrels for the wide shot, which blink before its end
  const int BASE = 6, BLINK_STEPS = 150;
  const int cannonX = game.cannonX(), left = cannonX - Starfall::CANNON_WIDTH / 2;
  drawPart(left, Starfall::GROUND - BASE, Starfall::CANNON_WIDTH, BASE, colors.accent);
  drawPart(cannonX - 2, Starfall::CANNON_TOP, 4, Starfall::CANNON_HEIGHT, colors.accent);
  if (game.wideSteps > BLINK_STEPS || game.wideSteps / 10 % 2 == 1) {
    drawPart(left, Starfall::CANNON_TOP + 2, 3, Starfall::CANNON_HEIGHT - 2, colors.accent);
    drawPart(left + Starfall::CANNON_WIDTH - 3, Starfall::CANNON_TOP + 2, 3, Starfall::CANNON_HEIGHT - 2, colors.accent);
  }
  if (!over) drawLives(game.lives, Starfall::LIVES);

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_STARFALL], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Swipe left or right to move the cannon by one column; it fires on its own.
void playStarfall() {
  const uint32_t FRAME_MS = 25;
  const uint32_t MAX_FRAME_MS = 100;  // a longer frame slows the game down rather than making the meteors jump
  const uint32_t STOP_DELAY_MS = 700;  // to see what happened
  const char *const BEST = "bestStarfall";
  enum { RUNNING, STOPPED, OVER } state = RUNNING;
  Starfall game(esp_random());
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastFrame = millis(), stopTime = 0;
  uint32_t late = 0;  // time not played yet, in ms

  drawStarfall(game, best);
  while (!isBootPressed()) {
    if (state != RUNNING) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      if (state == STOPPED) {
        if (millis() - stopTime < STOP_DELAY_MS) continue;
        game.clearSky();
      } else {
        if (swipe == SWIPE_NONE || millis() - stopTime < RESTART_DELAY_MS) continue;
        game = Starfall(esp_random());
      }
      xQueueReset(swipeQueue);
      late = 0;
      lastFrame = millis();
      state = RUNNING;
      drawStarfall(game, best);
      continue;
    }

    delay(1);  // lets the other tasks run, even if drawing takes the whole frame
    const uint32_t elapsed = millis() - lastFrame;
    if (elapsed < FRAME_MS) continue;
    lastFrame += elapsed;
    for (Swipe swipe = nextSwipe(0); swipe != SWIPE_NONE; swipe = nextSwipe(0)) {
      if (swipe == SWIPE_LEFT) game.moveCannon(-1);
      else if (swipe == SWIPE_RIGHT) game.moveCannon(1);
    }

    late += min(elapsed, MAX_FRAME_MS);
    for (; late >= Starfall::STEP_MS && state == RUNNING; late -= Starfall::STEP_MS) {
      if (game.step() != Starfall::LANDED) continue;
      state = game.lives == 0 ? OVER : STOPPED;
      stopTime = millis();
    }
    best = max(best, (uint32_t)game.score);
    drawStarfall(game, best);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Stone Drop ----------

void drawStones(const StoneDrop &game, uint32_t best, bool over) {
  const int CELL = 12, NEXT_CELL = 7, NEXT_TOP = 107;
  static_assert(StoneDrop::ROWS * CELL == GAME_BOARD);
  const int boardWidth = StoneDrop::COLUMNS * CELL, boardLeft = GAME_LEFT + (GAME_BOARD - boardWidth) / 2;
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t background = mixColors(colors.base, colors.surface, 60);
  // Each kind of block has its own shade
  auto stoneColor = [&](int kind) { return mixColors(colors.surface, colors.accent, 40 + kind * 9); };
  auto drawStone = [&](int column, int row, uint32_t rgb) {
    fillTile(boardLeft + column * CELL, GAME_TOP + row * CELL, CELL - 1, rgb);
  };

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(boardLeft, GAME_TOP, boardWidth, GAME_BOARD, background);
  for (int row = 0; row < StoneDrop::ROWS; row++) {
    const bool full = game.isFull(row);  // about to break
    for (int column = 0; column < StoneDrop::COLUMNS; column++) {
      const int cell = game.cells[row][column];
      if (cell != 0) drawStone(column, row, full ? colors.accent : stoneColor(cell - 1));
    }
  }

  // The falling block, and a hint of where it will land. There is no block while rows break.
  const int landing = game.shape != 0 && !over ? game.landingRow() : 0;
  for (bool hint : {true, false}) {
    for (int y = 0; y < StoneDrop::BOX && !over; y++) {
      for (int x = 0; x < StoneDrop::BOX; x++) {
        if (!StoneDrop::hasStone(game.shape, x, y)) continue;
        if (hint) drawStone(game.column + x, landing + y, mixColors(background, colors.accent, 15));
        else drawStone(game.column + x, game.row + y, colors.accent);
      }
    }
  }
  // The next block, in place of the status
  const int nextLeft = (GAME_LEFT - StoneDrop::BOX * NEXT_CELL) / 2;
  for (int y = 0; y < StoneDrop::BOX && !over; y++) {
    for (int x = 0; x < StoneDrop::BOX; x++) {
      if (!StoneDrop::hasStone(StoneDrop::SHAPES[game.nextKind], x, y)) continue;
      fillBox(nextLeft + x * NEXT_CELL, NEXT_TOP + y * NEXT_CELL, NEXT_CELL - 1, NEXT_CELL - 1, stoneColor(game.nextKind));
    }
  }

  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_STONES], lang.score, game.score, lang.bestScore, best, over ? lang.gameOver : "", over);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. Swipe left or right to move the block, up to turn it, down for a fast descent.
void playStones() {
  const uint32_t BREAK_MS = 250;  // the full rows are shown before they break
  const char *const BEST = "bestStones";
  enum { PLAYING, BREAKING, OVER } state = PLAYING;
  StoneDrop game(esp_random());
  uint32_t best = loadBest(BEST), savedBest = best;
  uint32_t lastChange = millis();

  drawStones(game, best, false);
  while (!isBootPressed()) {
    if (state == OVER) {
      if (nextSwipe(20) == SWIPE_NONE || millis() - lastChange < RESTART_DELAY_MS) continue;
      game = StoneDrop(esp_random());
      state = PLAYING;
      lastChange = millis();
      drawStones(game, best, false);
      continue;
    }

    // During a break, the swipes wait for the next block
    if (state == PLAYING) {
      Swipe swipe = nextSwipe(5);  // short, for the fast descent
      bool changed = false;
      if (swipe == SWIPE_LEFT) changed = game.moveBlock(-1);
      else if (swipe == SWIPE_RIGHT) changed = game.moveBlock(1);
      else if (swipe == SWIPE_UP) changed = game.rotate();
      else if (swipe == SWIPE_DOWN) game.drop();
      if (changed) drawStones(game, best, false);
    } else {
      delay(5);
    }
    if (millis() - lastChange < (state == BREAKING ? BREAK_MS : (uint32_t)game.fallMs())) continue;
    lastChange = millis();

    const StoneDrop::Result result = state == BREAKING ? game.breakRows() : game.fall();
    state = result == StoneDrop::LOST ? OVER : result == StoneDrop::BREAKING ? BREAKING : PLAYING;
    best = max(best, (uint32_t)game.score);
    drawStones(game, best, state == OVER);
    if (state == OVER && best != savedBest) {
      saveBest(BEST, best);
      savedBest = best;
    }
  }
  if (best != savedBest) saveBest(BEST, best);
}

// ---------- Maze ----------

// "best" is the best time for this size, or 0 if there is none
void drawMaze(const Maze &game, uint32_t seconds, uint32_t best) {
  const int WALL = 2;  // thickness
  static_assert((GAME_BOARD - WALL) % Maze::SIZES[0] == 0 && (GAME_BOARD - WALL) % Maze::SIZES[1] == 0 &&
                (GAME_BOARD - WALL) % Maze::SIZES[2] == 0 && (GAME_BOARD - WALL) % Maze::SIZES[3] == 0);
  const int cell = (GAME_BOARD - WALL) / game.size;  // with one wall
  const Language &lang = LANGUAGES[language];
  const Theme &colors = THEMES[theme];
  const uint32_t trail = mixColors(colors.surface, colors.accent, 20);

  std::fill(pixels, pixels + WIDTH * HEIGHT, toScreenColor(colors.base));
  fillBox(GAME_LEFT, GAME_TOP, GAME_BOARD, GAME_BOARD, colors.surface);
  for (int row = 0; row < game.size; row++) {
    for (int column = 0; column < game.size; column++) {
      if (game.visited[row][column]) fillBox(GAME_LEFT + column * cell, GAME_TOP + row * cell, cell + WALL, cell + WALL, trail);
    }
  }
  // The top and left walls of each cell, then the right and bottom sides of the maze. The entrance and the exit are open.
  for (int row = 0; row < game.size; row++) {
    for (int column = 0; column < game.size; column++) {
      const int left = GAME_LEFT + column * cell, top = GAME_TOP + row * cell;
      const bool isEntrance = column == 0 && row == game.startRow;
      if (!game.isOpen(column, row, Maze::UP)) fillBox(left, top, cell + WALL, WALL, colors.accent);
      if (!game.isOpen(column, row, Maze::LEFT) && !isEntrance) fillBox(left, top, WALL, cell + WALL, colors.accent);
    }
    if (row != game.endRow) fillBox(GAME_LEFT + GAME_BOARD - WALL, GAME_TOP + row * cell, WALL, cell + WALL, colors.accent);
  }
  fillBox(GAME_LEFT, GAME_TOP + GAME_BOARD - WALL, GAME_BOARD, WALL, colors.accent);

  const int space = cell - WALL, player = space > 6 ? space - 4 : space - 2;
  const int margin = WALL + (space - player) / 2;
  fillBox(GAME_LEFT + game.column * cell + margin, GAME_TOP + game.row * cell + margin, player, player, colors.accent);

  const bool solved = game.isSolved();
  const String size = String(game.size) + " x " + game.size;
  u8g2_ClearBuffer(&canvas);
  u8g2_SetDrawColor(&canvas, 1);
  drawGameSide(GAMES[GAME_MAZE], lang.seconds, seconds, lang.bestScore, best, solved ? lang.gameWon : size.c_str(), solved);
  paintLayer(colors.accent);
  sendPixels();
}

// Plays until the BOOT button is pressed. A swipe makes the player run up to the next choice.
// The mazes get larger and larger. The time starts with the first swipe.
void playMaze() {
  const uint32_t STEP_MS = 35;
  int level = 0;
  Maze game(level, esp_random());
  auto bestKey = [&]() { return String("bestMaze") + game.size; };
  uint32_t best = loadBest(bestKey().c_str());
  uint32_t startTime = 0, lastStep = 0, seconds = 0;
  bool started = false;

  drawMaze(game, seconds, best);
  while (!isBootPressed()) {
    if (game.isSolved()) {
      if (nextSwipe(20) == SWIPE_NONE || millis() - lastStep < RESTART_DELAY_MS) continue;
      level = min(level + 1, Maze::LEVELS - 1);
      game = Maze(level, esp_random());
      best = loadBest(bestKey().c_str());
      started = false;
      seconds = 0;
      drawMaze(game, seconds, best);
      continue;
    }

    bool changed = false;
    if (game.direction == Maze::NOWHERE) {
      Swipe swipe = nextSwipe(20);  // short, to notice the button
      int side = Maze::NOWHERE;
      if (swipe == SWIPE_RIGHT) side = Maze::RIGHT;
      else if (swipe == SWIPE_DOWN) side = Maze::DOWN;
      else if (swipe == SWIPE_LEFT) side = Maze::LEFT;
      else if (swipe == SWIPE_UP) side = Maze::UP;
      if (side != Maze::NOWHERE && !started) {
        started = true;
        startTime = millis();
      }
      if (side != Maze::NOWHERE) game.run(side);
    } else if (millis() - lastStep >= STEP_MS) {
      // The swipes made during a run wait for its end
      lastStep = millis();
      game.step();
      changed = true;
    } else {
      delay(2);
    }

    const uint32_t newSeconds = started ? (millis() - startTime) / 1000 : 0;
    if (newSeconds != seconds) {
      seconds = newSeconds;
      changed = true;
    }
    if (!changed) continue;
    const bool isBest = game.isSolved() && (best == 0 || seconds < best);
    if (isBest) best = max(seconds, (uint32_t)1);  // 0 = no time yet
    drawMaze(game, seconds, best);
    if (isBest) saveBest(bestKey().c_str(), best);
  }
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

// ---------- Touch screen ----------

// To call with each position of the finger. Returns a swipe as soon as the finger has moved far enough,
// then SWIPE_NONE until it is lifted: one gesture gives one swipe at most.
Swipe readSwipe(bool touched, int x, int y) {
  static bool tracking = false, finished = false;
  static int startX = 0, startY = 0;

  if (!touched) {
    tracking = false;
    return SWIPE_NONE;
  }
  if (!tracking) {
    tracking = true;
    finished = false;
    startX = x;
    startY = y;
  }
  int dx = x - startX, dy = y - startY;
  if (finished || max(abs(dx), abs(dy)) < SWIPE_DISTANCE) return SWIPE_NONE;

  finished = true;
  if (abs(dx) > abs(dy)) return dx > 0 ? SWIPE_RIGHT : SWIPE_LEFT;
  return dy > 0 ? SWIPE_DOWN : SWIPE_UP;
}

// Watches the touch screen all the time, so that no swipe is missed while a video plays
void swipeTask(void *) {
  initTouch();
  while (true) {
    int rawX = 0, rawY = 0;
    bool touched = waitTouch(TOUCH_RELEASE_MS) && readTouch(&rawX, &rawY);
    // The touch panel is in portrait and mirrored, the screen in landscape
    int x = screenReversed ? rawY : WIDTH - 1 - rawY;
    int y = screenReversed ? rawX : HEIGHT - 1 - rawX;
    Swipe swipe = readSwipe(touched, x, y);
    if (swipe != SWIPE_NONE) xQueueSend(swipeQueue, &swipe, 0);
  }
}

// Returns the next swipe, or SWIPE_NONE if there is none within "waitMs"
Swipe nextSwipe(uint32_t waitMs) {
  Swipe swipe = SWIPE_NONE;
  xQueueReceive(swipeQueue, &swipe, pdMS_TO_TICKS(waitMs));
  return swipe;
}

// Swipe down: next item, back to the first item after the last one
void onSwipeDown() {
  if (menu->count == 0) return;  // empty folder
  menu->selected = (menu->selected + 1) % menu->count;
  drawMenu();
}

// Swipe up: previous item, on to the last item after the first one
void onSwipeUp() {
  if (menu->count == 0) return;  // empty folder
  menu->selected = (menu->selected + menu->count - 1) % menu->count;
  drawMenu();
}

// Swipe right: open or apply the selected item
void onSwipeRight() {
  if (menu == &mainMenu && mainMenu.selected == MAIN_BROWSE) {
    mountCard();
    openFolder("/", "");
  } else if (menu == &browseMenu) {
    openSelectedEntry();
  } else if (menu == &mainMenu && mainMenu.selected == MAIN_GAMES) {
    gamesMenu.selected = 0;
    menu = &gamesMenu;
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_2048) {
    play2048();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_SNAKE) {
    playSnake();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_BREAKBRICK) {
    playBreakBrick();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_CONNECT4) {
    playConnect4();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_CHESS) {
    playChess();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_BLACKJACK) {
    playBlackjack();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_MAZE) {
    playMaze();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_FLAPPY) {
    playFlappy();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_MOLE) {
    playMole();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_PAINT) {
    playPaint();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_PINBALL) {
    playPinball();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_RALLY) {
    playRally();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_STARFALL) {
    playStarfall();
    drawMenu();
  } else if (menu == &gamesMenu && gamesMenu.selected == GAME_STONES) {
    playStones();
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
  // TODO: Shutdown does nothing for now
}

// Swipe left: back to the parent folder, or to the main menu
void onSwipeLeft() {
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
  prepareCard();
  pinMode(BOOT_BUTTON, INPUT_PULLUP);
  loadSettings();
  initScreen();
  drawMenu();
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  applyBrightness();

  swipeQueue = xQueueCreate(8, sizeof(Swipe));
  if (!swipeQueue || xTaskCreatePinnedToCore(swipeTask, "swipes", 4096, nullptr, 2, nullptr, 0) != pdPASS) {
    Serial.println("Cannot watch the touch screen");
    abort();
  }
}

void loop() {
  switch (nextSwipe(100)) {
    case SWIPE_DOWN: onSwipeDown(); break;
    case SWIPE_UP: onSwipeUp(); break;
    case SWIPE_RIGHT: onSwipeRight(); break;
    case SWIPE_LEFT: onSwipeLeft(); break;
    default: break;
  }
}