// Decodes JPEG files into a buffer of RGB565 pixels (high byte first).
// Images larger than the buffer are shrunk to fit; smaller ones keep their size. Both are centered.
//
// Not supported: progressive JPEG.
#pragma once

#include <FS.h>
#include <algorithm>
#include <vector>
#include "esp_heap_caps.h"
#include "esp_jpeg_common.h"
#include "esp_jpeg_dec.h"

// Why something failed. The explanations are in LANGUAGES, in the same order.
enum Reason {
  REASON_READ, REASON_NOT_JPEG, REASON_PROGRESSIVE, REASON_LAYOUT, REASON_CMYK,
  REASON_DAMAGED, REASON_MEMORY, REASON_VIDEO_SIZE, REASON_NO_FRAME, REASON_OTHER, REASON_COUNT,
  REASON_NONE = REASON_COUNT  // it worked
};

inline String errorDetails;  // technical details about the last error

// What the header of a JPEG says
struct JpegInfo {
  size_t position = 0;  // of the header in the file; 0 if there is none
  int type = 0;         // 0xC0 or 0xC1: baseline, 0xC2: progressive
  int bits = 0, width = 0, height = 0, channels = 0;
  int samplingX[4] = {}, samplingY[4] = {};
};

inline JpegInfo readJpegInfo(const uint8_t *data, size_t size) {
  JpegInfo info;
  if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return info;
  size_t i = 2;
  while (i + 9 < size && data[i] == 0xFF) {
    int marker = data[i + 1];
    if (marker == 0xFF) {  // padding
      i++;
      continue;
    }
    if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      info.position = i;
      info.type = marker;
      info.bits = data[i + 4];
      info.height = data[i + 5] << 8 | data[i + 6];
      info.width = data[i + 7] << 8 | data[i + 8];
      info.channels = data[i + 9];
      for (int c = 0; c < info.channels && c < 4 && i + 11 + c * 3 < size; c++) {
        info.samplingX[c] = data[i + 11 + c * 3] >> 4;
        info.samplingY[c] = data[i + 11 + c * 3] & 15;
      }
      break;
    }
    i += 2 + (data[i + 2] << 8 | data[i + 3]);
  }
  return info;
}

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

inline bool layoutSupported(const JpegInfo &info) {
  String name = layoutName(info);
  return name == "gray" || name == "4:4:4" || name == "4:2:2" || name == "4:2:0";
}

// Describes the content of a file, such as "4000x3000, baseline, 4:2:0, 8 bits"
inline String describeFile(const uint8_t *data, size_t size) {
  JpegInfo info = readJpegInfo(data, size);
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

// Finds the reason of a failure of the JPEG decoder, and fills errorDetails
inline Reason jpegFailure(const uint8_t *data, size_t size, const char *step, int code) {
  JpegInfo info = readJpegInfo(data, size);
  errorDetails = describeFile(data, size) + ". Step: " + step + ", code " + code;
  if (size < 2 || data[0] != 0xFF || data[1] != 0xD8) return REASON_NOT_JPEG;
  if (!info.position) return REASON_DAMAGED;
  if (info.type == 0xC2) return REASON_PROGRESSIVE;
  if (info.channels == 4) return REASON_CMYK;
  if (code == JPEG_ERR_UNSUPPORT_FMT || code == JPEG_ERR_UNSUPPORT_STD) return layoutSupported(info) ? REASON_OTHER : REASON_LAYOUT;
  if (code == JPEG_ERR_NO_MEM) return REASON_MEMORY;
  if (code == JPEG_ERR_FAIL || code == JPEG_ERR_NO_MORE_DATA || code == JPEG_ERR_BAD_DATA) return REASON_DAMAGED;
  return REASON_OTHER;
}

// Receives the rows of an image one by one, and writes the averaged pixels to the output
class ImageScaler {
public:
  ImageScaler(uint16_t *output, int outputWidth, int outputHeight)
    : output(output), outputWidth(outputWidth), outputHeight(outputHeight) {}

  // The rows have rowWidth x rowCount pixels. The image has the proportions imageWidth x imageHeight,
  // which can be larger if the decoder has already shrunk it.
  void begin(uint32_t rowWidth, uint32_t rowCount, uint32_t imageWidth, uint32_t imageHeight) {
    inWidth = rowWidth;
    inHeight = rowCount;
    width = imageWidth;
    height = imageHeight;
    if (width > outputWidth || height > outputHeight) {
      if ((uint64_t)imageWidth * outputHeight > (uint64_t)imageHeight * outputWidth) {
        width = outputWidth;
        height = std::max<uint32_t>(1, (uint64_t)imageHeight * outputWidth / imageWidth);
      } else {
        height = outputHeight;
        width = std::max<uint32_t>(1, (uint64_t)imageWidth * outputHeight / imageHeight);
      }
    }
    width = std::min(width, inWidth);
    height = std::min(height, inHeight);
    sums.assign(width * 3, 0);
    counts.assign(width, 0);
  }

  // "rgb" has 3 bytes per pixel
  void addRow(const uint8_t *rgb) {
    if (row >= inHeight) return;
    uint32_t x = 0, position = 0;
    for (uint32_t i = 0; i < inWidth; i++, rgb += 3) {
      sums[x * 3] += rgb[0];
      sums[x * 3 + 1] += rgb[1];
      sums[x * 3 + 2] += rgb[2];
      counts[x]++;
      position += width;
      if (position >= inWidth) {
        position -= inWidth;
        x++;
      }
    }
    row++;
    rowPosition += height;
    if (rowPosition >= inHeight) {
      rowPosition -= inHeight;
      writeRow();
    }
  }

private:
  void writeRow() {
    uint16_t *out = output + ((outputHeight - height) / 2 + outRow) * outputWidth + (outputWidth - width) / 2;
    for (uint32_t x = 0; x < width; x++) {
      uint32_t r = sums[x * 3] / counts[x], g = sums[x * 3 + 1] / counts[x], b = sums[x * 3 + 2] / counts[x];
      out[x] = __builtin_bswap16(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
    outRow++;
    std::fill(sums.begin(), sums.end(), 0);
    std::fill(counts.begin(), counts.end(), 0);
  }

  uint16_t *output;
  uint32_t outputWidth, outputHeight;
  uint32_t inWidth = 0, inHeight = 0;  // rows received
  uint32_t width = 0, height = 0;      // on the screen
  uint32_t row = 0, rowPosition = 0, outRow = 0;
  std::vector<uint32_t> sums, counts;
};

// Decodes a 4:4:0 image, a layout that the decoder does not know.
// Its blocks of 8x8 pixels are stored in the same order as in a 4:2:2 image: 2 of brightness, 1 of blue, 1 of red.
// Only their position differs: the 2 brightness blocks are one above the other in 4:4:0, and side by side in 4:2:2.
// So the header is changed to 4:2:2, with the size that gives the same number of blocks, then the pixels are put
// back in place. The decoder gives 8 lines at a time, which become 16 lines of the image.
inline Reason decode440(uint8_t *data, size_t size, const JpegInfo &info, ImageScaler &scaler) {
  const int columns = (info.width + 7) / 8, blockRows = (info.height + 15) / 16;
  const int decodedWidth = columns * 16, decodedHeight = blockRows * 8;
  const size_t lineSize = decodedWidth * 2;  // CbYCrY: 4 bytes for 2 pixels

  uint8_t *header = data + info.position;
  uint8_t original[12];
  memcpy(original, header, sizeof(original));
  header[5] = decodedHeight >> 8;
  header[6] = decodedHeight & 0xFF;
  header[7] = decodedWidth >> 8;
  header[8] = decodedWidth & 0xFF;
  header[11] = 0x21;

  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  config.output_type = JPEG_PIXEL_FORMAT_CbYCrY;
  config.block_enable = true;
  jpeg_dec_handle_t decoder = nullptr;
  jpeg_dec_io_t io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  jpeg_dec_header_info_t decodedInfo = {};
  int bufferSize = 0, count = 0;
  const char *step = "4:4:0 open";
  uint8_t *lines = nullptr;

  jpeg_error_t error = jpeg_dec_open(&config, &decoder);
  if (error == JPEG_ERR_OK) {
    step = "4:4:0 header";
    error = jpeg_dec_parse_header(decoder, &io, &decodedInfo);
  }
  if (error == JPEG_ERR_OK) error = jpeg_dec_get_outbuf_len(decoder, &bufferSize);
  if (error == JPEG_ERR_OK) error = jpeg_dec_get_process_count(decoder, &count);
  if (error == JPEG_ERR_OK && (count != blockRows || bufferSize < (int)(lineSize * 8))) {
    step = "4:4:0 blocks";
    error = JPEG_ERR_INVALID_PARAM;
  }
  if (error == JPEG_ERR_OK) {
    lines = (uint8_t *)heap_caps_aligned_alloc(16, bufferSize, MALLOC_CAP_SPIRAM);
    if (!lines) error = JPEG_ERR_NO_MEM;
  }

  if (error == JPEG_ERR_OK) {
    step = "4:4:0 decode";
    io.outbuf = lines;
    std::vector<uint8_t> rgb(info.width * 3);
    scaler.begin(info.width, info.height, info.width, info.height);
    for (int block = 0; block < blockRows; block++) {
      error = jpeg_dec_process(decoder, &io);
      if (error != JPEG_ERR_OK) break;
      for (int line = 0; line < 16 && block * 16 + line < info.height; line++) {
        const uint8_t *brightness = lines + (line % 8) * lineSize + (line / 8) * 16 + 1;
        const uint8_t *colors = lines + (line / 2) * lineSize;
        for (int x = 0; x < info.width; x++) {
          int y = brightness[(x / 8 * 16 + x % 8) * 2];
          int blue = colors[x * 4] - 128, red = colors[x * 4 + 2] - 128;
          rgb[x * 3] = std::clamp(y + (91881 * red + 32768) / 65536, 0, 255);
          rgb[x * 3 + 1] = std::clamp(y - (22554 * blue + 46802 * red + 32768) / 65536, 0, 255);
          rgb[x * 3 + 2] = std::clamp(y + (116130 * blue + 32768) / 65536, 0, 255);
        }
        scaler.addRow(rgb.data());
      }
    }
  }
  if (decoder) jpeg_dec_close(decoder);
  heap_caps_free(lines);
  memcpy(header, original, sizeof(original));  // so that an error describes the real image
  return error == JPEG_ERR_OK ? REASON_NONE : jpegFailure(data, size, step, error);
}

inline Reason decodeJpegFile(uint8_t *data, size_t size, ImageScaler &scaler) {
  const size_t MAX_DECODED = 3 * 1024 * 1024;

  // The layout means nothing for a gray image, but the decoder refuses some of them: declares the usual one
  JpegInfo header = readJpegInfo(data, size);
  if (header.position && header.channels == 1) data[header.position + 11] = 0x11;
  if (header.position && header.type <= 0xC1 && header.width && header.height && layoutName(header) == "4:4:0") {
    return decode440(data, size, header, scaler);
  }

  // Size of the image
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();  // RGB888
  jpeg_dec_handle_t decoder = nullptr;
  jpeg_error_t error = jpeg_dec_open(&config, &decoder);
  if (error != JPEG_ERR_OK) return jpegFailure(data, size, "open", error);
  jpeg_dec_io_t io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  jpeg_dec_header_info_t info = {};
  error = jpeg_dec_parse_header(decoder, &io, &info);
  jpeg_dec_close(decoder);
  if (error != JPEG_ERR_OK || !info.width || !info.height) return jpegFailure(data, size, "header", error);

  // Large images are shrunk by the decoder, by 2, 4 or 8, to fit in memory
  const uint32_t imageWidth = info.width, imageHeight = info.height;
  uint32_t width = imageWidth, height = imageHeight;
  for (int divider = 2; (size_t)width * height * 3 > MAX_DECODED; divider *= 2) {
    if (divider > 8) {
      jpegFailure(data, size, "shrink", 0);
      return REASON_MEMORY;
    }
    width = (imageWidth + divider * 8 - 1) / (divider * 8) * 8;  // must be a multiple of 8
    height = (imageHeight + divider * 8 - 1) / (divider * 8) * 8;
    if (width * 8 <= imageWidth) width += 8;  // the decoder wants more than 1/8
    if (height * 8 <= imageHeight) height += 8;
  }
  if (width != imageWidth || height != imageHeight) {
    config.scale.width = width;
    config.scale.height = height;
  }

  error = jpeg_dec_open(&config, &decoder);
  if (error != JPEG_ERR_OK) return jpegFailure(data, size, "open", error);
  Reason result;
  uint8_t *decoded = nullptr;
  int decodedSize = 0;
  size_t rowSize = (width + width % 2) * 3;  // the decoder pads odd widths by 1 pixel
  io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  error = jpeg_dec_parse_header(decoder, &io, &info);
  if (error == JPEG_ERR_OK) error = jpeg_dec_get_outbuf_len(decoder, &decodedSize);
  if (error != JPEG_ERR_OK) {
    result = jpegFailure(data, size, "scale", error);
  } else if (decodedSize < (int)(rowSize * height)) {
    result = jpegFailure(data, size, "buffer", decodedSize);
  } else {
    decoded = (uint8_t *)heap_caps_aligned_alloc(16, decodedSize, MALLOC_CAP_SPIRAM);
    io.outbuf = decoded;
    if (!decoded) {
      jpegFailure(data, size, "memory", decodedSize);
      result = REASON_MEMORY;
    } else {
      error = jpeg_dec_process(decoder, &io);
      result = error == JPEG_ERR_OK ? REASON_NONE : jpegFailure(data, size, "decode", error);
    }
  }
  jpeg_dec_close(decoder);

  if (result == REASON_NONE) {
    scaler.begin(width, height, imageWidth, imageHeight);
    for (uint32_t y = 0; y < height; y++) scaler.addRow(decoded + y * rowSize);
  }
  heap_caps_free(decoded);
  return result;
}

// Returns REASON_NONE if it worked
inline Reason decodeImage(File &file, uint16_t *output, int outputWidth, int outputHeight) {
  const size_t CHUNK_SIZE = 16 * 1024;
  size_t size = file ? file.size() : 0;
  if (size == 0) {
    errorDetails = file ? "The file is empty (0 bytes)" : "Cannot open the file";
    return REASON_READ;
  }

  // The SD card is read through a small buffer in the internal memory, then copied to the PSRAM
  uint8_t *data = (uint8_t *)heap_caps_aligned_alloc(16, size, MALLOC_CAP_SPIRAM);
  uint8_t *chunk = (uint8_t *)heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  size_t done = 0;
  while (data && chunk && done < size) {
    size_t n = file.read(chunk, std::min(CHUNK_SIZE, size - done));
    if (n == 0) break;
    memcpy(data + done, chunk, n);
    done += n;
  }

  Reason result;
  if (!data || !chunk) {
    errorDetails = String("File of ") + size / 1024 + " KB, free memory: " + ESP.getFreePsram() / 1024 + " KB";
    result = REASON_MEMORY;
  } else if (done < size) {
    errorDetails = String("Read ") + done + " of " + size + " bytes";
    result = REASON_READ;
  } else {
    ImageScaler scaler(output, outputWidth, outputHeight);
    result = decodeJpegFile(data, size, scaler);
  }
  heap_caps_free(data);
  heap_caps_free(chunk);
  return result;
}
