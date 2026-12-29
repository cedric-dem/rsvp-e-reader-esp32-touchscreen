// Describes JPEG files, to explain why some of them cannot be shown
#pragma once

#include <Arduino.h>

// What the header of a JPEG says
struct JpegInfo {
  size_t position = 0;  // 0 if there is no image header, otherwise where it is (or 1 if it is not in memory)
  int type = 0;         // 0xC0 or 0xC1: baseline, 0xC2: progressive
  int bits = 0, width = 0, height = 0, channels = 0;
  int samplingX[4] = {}, samplingY[4] = {};
};

// How the colors are stored, such as "4:2:0"
inline String layoutName(const JpegInfo &info) {
  if (info.channels == 1) return "gray";
  if (info.channels == 4) return "4 channels";
  if (info.samplingX[1] == 1 && info.samplingY[1] == 1 && info.samplingX[2] == 1 && info.samplingY[2] == 1) {
    switch (info.samplingX[0] * 10 + info.samplingY[0]) {
      case 11: return "4:4:4";
      case 21: return "4:2:2";
      case 22: return "4:2:0";
      case 12: return "4:4:0";
      case 41: return "4:1:1";
    }
  }
  String name = "layout";
  for (int c = 0; c < info.channels && c < 4; c++) name += String(" ") + info.samplingX[c] + "x" + info.samplingY[c];
  return name;
}

// Describes the content of a file, such as "4000x3000, baseline, 4:2:0, 8 bits"
// "data" is the start of the file.
inline String describeFile(const JpegInfo &info, const uint8_t *data, size_t size) {
  if (info.position) {
    String type = info.type == 0xC2 ? String("progressive") : info.type <= 0xC1 ? String("baseline") : "type " + String(info.type, HEX);
    return String(info.width) + "x" + info.height + ", " + type + ", " + layoutName(info) + ", " + info.bits + " bits";
  }
  if (size < 12) return String(size) + " bytes";
  if (data[0] == 0xFF && data[1] == 0xD8) return "JPEG without image header";
  if (!memcmp(data, "\x89PNG", 4)) return "content: PNG";
  if (!memcmp(data, "GIF8", 4)) return "content: GIF";
  if (!memcmp(data, "BM", 2)) return "content: BMP";
  if (!memcmp(data + 8, "WEBP", 4)) return "content: WebP";
  if (!memcmp(data + 4, "ftyp", 4)) return "content: HEIC, AVIF or MP4";
  char start[32];
  snprintf(start, sizeof(start), "starts with %02X %02X %02X %02X", data[0], data[1], data[2], data[3]);
  return start;
}
