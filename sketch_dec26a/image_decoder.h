// Decodes JPEG files into a buffer of RGB565 pixels (high byte first).
// Images larger than the buffer are shrunk to fit; smaller ones keep their size. Both are centered.
//
// Not supported: progressive JPEG.
#pragma once

#include <FS.h>
#include <algorithm>
#include <memory>
#include <vector>
#include "esp_heap_caps.h"
#include "jpeg_decoder.h"
#include "jpeg_info.h"
#include "reason.h"

inline uint16_t toRgb565(uint32_t r, uint32_t g, uint32_t b) {
  return __builtin_bswap16(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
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
      out[x] = toRgb565(r, g, b);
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

// Returns REASON_NONE if it worked. The file is decoded while it is read, as it can be larger than the memory.
inline Reason decodeImage(File &file, uint16_t *output, int outputWidth, int outputHeight) {
  const size_t CHUNK_SIZE = 16 * 1024;
  size_t size = file ? file.size() : 0;
  if (size == 0) {
    errorDetails = file ? "The file is empty (0 bytes)" : "Cannot open the file";
    return REASON_READ;
  }
  uint8_t start[12] = {};
  size_t startSize = file.read(start, sizeof(start));
  uint8_t *chunk = (uint8_t *)heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  std::unique_ptr<JpegDecoder> decoder(new (std::nothrow) JpegDecoder);
  Reason result;
  if (startSize == 0 || !file.seek(0)) {
    errorDetails = String("Read 0 of ") + size + " bytes";
    result = REASON_READ;
  } else if (!chunk || !decoder) {
    errorDetails = String("Free memory: ") + ESP.getFreeHeap() / 1024 + " KB";
    result = REASON_MEMORY;
  } else {
    decoder->begin(file, chunk, CHUNK_SIZE);
    result = decoder->readHeader();
    const int width = decoder->info.width, height = decoder->info.height;
    if (result == REASON_NONE) {
      // Large images are first shrunk by the decoder, which is faster and takes less memory
      bool eighth = width >= outputWidth * 8 || height >= outputHeight * 8;
      ImageScaler scaler(output, outputWidth, outputHeight);
      scaler.begin(eighth ? (width + 7) / 8 : width, eighth ? (height + 7) / 8 : height, width, height);
      result = decoder->decode(eighth, [&](const uint8_t *rgb) { scaler.addRow(rgb); });
    }
    if (result != REASON_NONE) errorDetails = describeFile(decoder->info, start, startSize) + ". Step: " + decoder->step;
  }
  heap_caps_free(chunk);
  return result;
}
