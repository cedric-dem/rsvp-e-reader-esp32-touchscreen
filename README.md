# RSVP e-reader for ESP32-C6

A pocket e-reader that shows books **one word at a time**, always at the same place on the screen. This technique is called RSVP (*Rapid Serial Visual Presentation*): your eyes stay still while the words come to you, which makes a 1.47" screen enough to read a whole novel.

It reads `.epub` and `.txt` files from a microSD card, and runs on the **Waveshare ESP32-C6-Touch-LCD-1.47**.

## Features

- **EPUB and plain text**, read directly from the card with no conversion. Books are streamed, so they can be larger than the memory of the ESP32.
- **Natural rhythm**: long words and the ends of sentences stay longer on the screen.
- **Progress bars** while reading: speed, chapter or battery, or none at all.
- **8 themes**: Dark, Light, Matrix, Pastel, Sepia, Red, Blue and Amber.
- **3 menu languages**: English, French and Spanish.
- **Adjustable brightness**, and a screen that can be rotated by 180°. The options are kept when the power is off.
- Also opens JPEG images and MJPEG videos.

## Hardware

- [Waveshare ESP32-C6-Touch-LCD-1.47](https://www.waveshare.com/esp32-c6-touch-lcd-1.47.htm) (172x320 screen, touch, microSD slot)
- A microSD card formatted as **FAT32** (not exFAT)
- A USB-C data cable
- Optional: a 3.7 V lithium battery

> **Take the "Touch" version of the board.** The one without touch has different pins and another screen controller, so it will not work.

## Flashing

### With the Arduino IDE

1. In the Boards Manager, install **esp32** by Espressif Systems, version 3.x.
2. In the Library Manager, install **U8g2** by oliver.
3. Open `sketch_dec26a/sketch_dec26a.ino`.
4. In the **Tools** menu, choose:

   | Setting | Value |
   | --- | --- |
   | Board | ESP32C6 Dev Module |
   | USB CDC On Boot | Enabled |
   | Flash Size | 8MB (64Mb) |
   | Partition Scheme | 8M with spiffs (3MB APP/1.5MB SPIFFS) |

5. Connect the board, select its port, and click **Upload**.

If the board is not detected, hold **BOOT** while you plug in the USB cable, then upload again.

### With arduino-cli

From the root of the repository, replacing `COM3` with the port of your board:

```sh
arduino-cli core install esp32:esp32
arduino-cli lib install U8g2
arduino-cli compile --upload -p COM3 --fqbn esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=default_8MB sketch_dec26a
```

## Reading a book

1. Copy your books to the microSD card, in folders if you like, and insert it.
2. Open **Browse files** and choose a book. It starts right away.

Everything is controlled with swipes:

| Swipe | In the menus | In a book |
| --- | --- | --- |
| Right | Open or apply the selected item | Next progress bar |
| Left | Back | Close the book |
| Down | Next item | - |
| Up | Previous item | - |

### Reading speed

The default speed is 300 words per minute. To change it, edit `WORDS_PER_MINUTE` in `sketch_dec26a.ino` (from 100 to 500, in steps of 25) and flash the board again.

This is the speed for short words. The time is then adjusted for each word:

- +5% for each character after the fifth
- x1.5 after `,` `;` `:`
- x2 after `.` `!` `?`

### Supported books

**EPUB**: the chapters are shown in the order of the book, without images or formatting. Books protected by DRM cannot be opened.

**Text**: UTF-8, UTF-16 (with a byte order mark) and Windows-1252 are detected automatically. To split a text file into chapters, put `<New_Page>` between them, separated from the text by spaces or line breaks:

```text
The end of the first chapter.
<New_Page>
The start of the second one.
```

The fonts cover Latin alphabets, accents included. Characters they don't have are shown as `?`.

### Current limitations

- The position in a book is not saved: it always opens at the beginning.
- Reading cannot be paused.
- Two of the progress bars are still placeholders, and **Shutdown** does nothing yet.

## Images and videos

- **Images**: `.jpg` and `.jpeg`, baseline only (not progressive). Large ones are shrunk to fit the screen.
- **Videos**: `.mjpeg` and `.mjpg`, 320x172 at most, played at 20 frames per second without sound. Swipe down to pause.

A video can be converted with [FFmpeg](https://ffmpeg.org/):

```sh
ffmpeg -i input.mp4 -an -vf "fps=20,scale=320:172:force_original_aspect_ratio=decrease:force_divisible_by=2" -pix_fmt yuvj420p -c:v mjpeg -q:v 5 output.mjpeg
```

## One more thing

Need a break between two chapters? The **Games** menu hides a few classics, from Tetris and Snake to 2048 and Pacman.
