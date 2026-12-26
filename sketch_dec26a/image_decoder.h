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

enum ImageResult { IMAGE_OK, IMAGE_BAD, IMAGE_TOO_LARGE };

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

inline ImageResult decodeJpegFile(uint8_t *data, size_t size, ImageScaler &scaler) {
  const size_t MAX_DECODED = 3 * 1024 * 1024;

  // Size of the image
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();  // RGB888
  jpeg_dec_handle_t decoder = nullptr;
  if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return IMAGE_TOO_LARGE;
  jpeg_dec_io_t io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  jpeg_dec_header_info_t info = {};
  jpeg_error_t error = jpeg_dec_parse_header(decoder, &io, &info);
  jpeg_dec_close(decoder);
  if (error != JPEG_ERR_OK || !info.width || !info.height) return IMAGE_BAD;

  // Large images are shrunk by the decoder, by 2, 4 or 8, to fit in memory
  const uint32_t imageWidth = info.width, imageHeight = info.height;
  uint32_t width = imageWidth, height = imageHeight;
  for (int divider = 2; (size_t)width * height * 3 > MAX_DECODED; divider *= 2) {
    if (divider > 8) return IMAGE_TOO_LARGE;
    width = (imageWidth + divider * 8 - 1) / (divider * 8) * 8;  // must be a multiple of 8
    height = (imageHeight + divider * 8 - 1) / (divider * 8) * 8;
  }
  if (width != imageWidth || height != imageHeight) {
    config.scale.width = width;
    config.scale.height = height;
  }

  if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return IMAGE_TOO_LARGE;
  ImageResult result = IMAGE_BAD;
  uint8_t *decoded = nullptr;
  int decodedSize = 0;
  io = {};
  io.inbuf = data;
  io.inbuf_len = size;
  if (jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK
      && jpeg_dec_get_outbuf_len(decoder, &decodedSize) == JPEG_ERR_OK
      && decodedSize >= (int)(width * height * 3)) {
    decoded = (uint8_t *)heap_caps_aligned_alloc(16, decodedSize, MALLOC_CAP_SPIRAM);
    io.outbuf = decoded;
    if (!decoded) result = IMAGE_TOO_LARGE;
    else if (jpeg_dec_process(decoder, &io) == JPEG_ERR_OK) result = IMAGE_OK;
  }
  jpeg_dec_close(decoder);

  if (result == IMAGE_OK) {
    scaler.begin(width, height, imageWidth, imageHeight);
    for (uint32_t y = 0; y < height; y++) scaler.addRow(decoded + y * width * 3);
  }
  heap_caps_free(decoded);
  return result;
}

inline ImageResult decodeImage(File &file, uint16_t *output, int outputWidth, int outputHeight) {
  size_t size = file ? file.size() : 0;
  if (size == 0) return IMAGE_BAD;
  uint8_t *data = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  if (!data) return IMAGE_TOO_LARGE;
  ImageScaler scaler(output, outputWidth, outputHeight);
  ImageResult result = IMAGE_BAD;
  if (file.read(data, size) == size) result = decodeJpegFile(data, size, scaler);
  heap_caps_free(data);
  return result;
}
