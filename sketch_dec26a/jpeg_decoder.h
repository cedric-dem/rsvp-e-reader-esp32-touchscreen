// Small decoder of baseline JPEG files, for the chips without PSRAM that Espressif's decoder doesn't support.
// It keeps only one row of blocks in memory, so the size of the file doesn't matter.
// Supports gray images and all the usual color layouts (4:4:4, 4:2:2, 4:2:0, 4:4:0, 4:1:1).
#pragma once

#include <FS.h>
#include <algorithm>
#include <vector>
#include "jpeg_info.h"
#include "reason.h"

#pragma GCC push_options
#pragma GCC optimize("O2")

class JpegDecoder {
public:
  JpegInfo info;             // filled by readHeader()
  const char *step = "";     // where it failed

  // The file is read through "buffer"
  void begin(File &source, uint8_t *buffer, size_t size) {
    reset();
    file = &source;
    fileBuffer = buffer;
    fileBufferSize = size;
    in = end = buffer;
  }

  // The whole JPEG is in memory
  void begin(const uint8_t *data, size_t size) {
    reset();
    in = data;
    end = data + size;
  }

  // Reads everything that is before the pixels
  Reason readHeader() {
    step = "header";
    if (nextByte() != 0xFF || nextByte() != 0xD8) return REASON_NOT_JPEG;
    while (true) {
      int marker = nextByte();
      if (marker != 0xFF) return REASON_DAMAGED;
      while (marker == 0xFF) marker = nextByte();
      if (marker < 0 || marker == 0xD9) return REASON_DAMAGED;
      if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;  // without content
      int left = next16() - 2;
      if (left < 0) return REASON_DAMAGED;

      Reason reason = REASON_NONE;
      bool isFrame = marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
      if (isFrame) reason = readFrame(marker, left);
      else if (marker == 0xC4) reason = readHuffman(left);
      else if (marker == 0xDB) reason = readQuantization(left);
      else if (marker == 0xDD && left >= 2) {
        restartInterval = next16();
        left -= 2;
      } else if (marker == 0xDA) return readScan(left);
      if (reason != REASON_NONE) return reason;
      while (left-- > 0) {
        if (nextByte() < 0) return REASON_DAMAGED;
      }
    }
  }

  // Decodes the pixels after readHeader(). Calls onRow(rgb) for each row, with 3 bytes per pixel.
  // With "eighth", the image is 8 times smaller (rounded up), which is much faster.
  template<typename OnRow>
  Reason decode(bool eighth, OnRow onRow) {
    step = "decode";
    const int blockSize = eighth ? 1 : 8;
    const int columns = (info.width + 8 * maxX - 1) / (8 * maxX), rows = (info.height + 8 * maxY - 1) / (8 * maxY);
    const int width = eighth ? (info.width + 7) / 8 : info.width;
    int rowsLeft = eighth ? (info.height + 7) / 8 : info.height;

    std::vector<uint8_t> planes[3];
    for (int c = 0; c < info.channels; c++) {
      size_t size = (size_t)columns * info.samplingX[c] * blockSize * info.samplingY[c] * blockSize;
      // A vector would stop the program without enough memory
      if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < size + 16 * 1024) return REASON_MEMORY;
      planes[c].resize(size);
    }
    std::vector<uint8_t> rgb(width * 3);

    int untilRestart = restartInterval;
    for (int row = 0; row < rows; row++) {
      for (int column = 0; column < columns; column++) {
        if (restartInterval && untilRestart-- == 0) {
          if (!restart()) return REASON_DAMAGED;
          untilRestart = restartInterval - 1;
        }
        for (int c = 0; c < info.channels; c++) {
          const int stride = columns * info.samplingX[c] * blockSize;
          for (int y = 0; y < info.samplingY[c]; y++) {
            for (int x = 0; x < info.samplingX[c]; x++) {
              uint8_t *out = planes[c].data() + y * blockSize * stride + (column * info.samplingX[c] + x) * blockSize;
              if (!decodeBlock(components[c], eighth, out, stride)) return REASON_DAMAGED;
            }
          }
        }
      }
      for (int line = 0; line < maxY * blockSize && rowsLeft > 0; line++, rowsLeft--) {
        const uint8_t *lines[3];
        for (int c = 0; c < info.channels; c++) {
          lines[c] = planes[c].data() + (line >> components[c].shiftY) * columns * info.samplingX[c] * blockSize;
        }
        convertRow(lines, width, rgb.data());
        onRow((const uint8_t *)rgb.data());
      }
    }
    return REASON_NONE;
  }

private:
  static const int FAST_BITS = 9;

  struct Huffman {
    uint16_t fast[1 << FAST_BITS];  // length << 8 | symbol, or 0 for the longer codes
    uint32_t limit[17];             // first code after those of each length, aligned on 16 bits
    int offset[17];                 // position of a symbol = code + offset
    uint8_t symbols[256];
    bool defined;
  };

  struct Component {
    int id, quantization, dc, ac, shiftX, shiftY, previous;
  };

  File *file;
  uint8_t *fileBuffer;
  size_t fileBufferSize;
  const uint8_t *in, *end;
  Huffman tables[2][4];  // DC, AC
  uint16_t quantization[4][64];
  Component components[4];
  int maxX, maxY, restartInterval;
  uint32_t bits;  // the next one is the highest
  int bitCount, marker, missing;

  void reset() {
    info = JpegInfo();
    file = nullptr;
    for (auto &kind : tables) {
      for (Huffman &table : kind) table.defined = false;
    }
    memset(quantization, 0, sizeof(quantization));
    memset(components, 0, sizeof(components));
    maxX = maxY = 1;
    restartInterval = 0;
    clearBits();
  }

  // ----- Input -----

  int nextByte() {
    if (in == end) {
      if (!file) return -1;
      size_t n = file->read(fileBuffer, fileBufferSize);
      if (n == 0 || n > fileBufferSize) return -1;
      in = fileBuffer;
      end = fileBuffer + n;
    }
    return *in++;
  }

  int next16() {
    int high = nextByte(), low = nextByte();
    return high < 0 || low < 0 ? -1 : high << 8 | low;
  }

  void clearBits() {
    bits = 0;
    bitCount = marker = missing = 0;
  }

  // Makes sure that at least 25 bits are ready. Zeros are added after the end of the data.
  void fillBits() {
    while (bitCount <= 24) {
      int byte = marker ? -1 : nextByte();
      if (byte == 0xFF) {
        do byte = nextByte(); while (byte == 0xFF);
        if (byte == 0) byte = 0xFF;
        else {
          marker = byte < 0 ? 0xD9 : byte;
          byte = -1;
        }
      } else if (byte < 0 && !marker) {
        marker = 0xD9;
      }
      if (byte < 0) {
        missing++;
        byte = 0;
      }
      bits |= (uint32_t)byte << (24 - bitCount);
      bitCount += 8;
    }
  }

  void skipBits(int count) {
    bits <<= count;
    bitCount -= count;
  }

  bool restart() {
    int found = marker;
    while (found < 0xD0 || found > 0xD7) {
      if (found == 0xD9) return false;
      int byte = nextByte();
      if (byte < 0) return false;
      if (byte != 0xFF) continue;
      while (byte == 0xFF) byte = nextByte();
      if (byte < 0) return false;
      found = byte;
    }
    clearBits();
    for (Component &component : components) component.previous = 0;
    return true;
  }

  // ----- Header -----

  Reason readFrame(int type, int &left) {
    if (left < 6) return REASON_DAMAGED;
    info.position = 1;
    info.type = type;
    info.bits = nextByte();
    info.height = next16();
    info.width = next16();
    info.channels = nextByte();
    left -= 6;
    if (info.channels < 1 || info.channels > 4 || left < info.channels * 3) return REASON_DAMAGED;
    for (int c = 0; c < info.channels; c++) {
      components[c].id = nextByte();
      int sampling = nextByte();
      info.samplingX[c] = sampling >> 4;
      info.samplingY[c] = sampling & 15;
      components[c].quantization = nextByte() & 3;
      left -= 3;
    }
    if (type == 0xC2) return REASON_PROGRESSIVE;
    if (info.channels == 4) return REASON_CMYK;
    if (type > 0xC1 || info.bits != 8) return REASON_OTHER;
    if (info.width <= 0 || info.height <= 0) return REASON_DAMAGED;
    if (info.channels == 2) return REASON_LAYOUT;

    if (info.channels == 1) info.samplingX[0] = info.samplingY[0] = 1;  // the layout means nothing for a gray image
    for (int c = 0; c < info.channels; c++) {
      maxX = std::max(maxX, info.samplingX[c]);
      maxY = std::max(maxY, info.samplingY[c]);
    }
    for (int c = 0; c < info.channels; c++) {
      components[c].shiftX = shiftFor(maxX, info.samplingX[c]);
      components[c].shiftY = shiftFor(maxY, info.samplingY[c]);
      if (components[c].shiftX < 0 || components[c].shiftY < 0) return REASON_LAYOUT;
    }
    return REASON_NONE;
  }

  static int shiftFor(int largest, int sampling) {
    for (int shift = 0; shift <= 2; shift++) {
      if (sampling > 0 && sampling << shift == largest) return shift;
    }
    return -1;
  }

  Reason readQuantization(int &left) {
    while (left >= 65) {
      int kind = nextByte();
      bool wide = kind >> 4;
      if (kind < 0 || (kind & 15) > 3 || (wide && left < 129)) return REASON_DAMAGED;
      for (int i = 0; i < 64; i++) quantization[kind & 3][i] = wide ? next16() : nextByte();
      left -= wide ? 129 : 65;
    }
    return REASON_NONE;
  }

  Reason readHuffman(int &left) {
    while (left >= 17) {
      int kind = nextByte();
      if (kind < 0 || (kind >> 4) > 1 || (kind & 15) > 3) return REASON_DAMAGED;
      Huffman &table = tables[kind >> 4][kind & 3];
      int counts[17] = {}, total = 0;
      for (int length = 1; length <= 16; length++) {
        counts[length] = nextByte();
        if (counts[length] < 0) return REASON_DAMAGED;
        total += counts[length];
      }
      left -= 17 + total;
      if (total > 256 || left < 0) return REASON_DAMAGED;
      for (int i = 0; i < total; i++) table.symbols[i] = nextByte();

      memset(table.fast, 0, sizeof(table.fast));
      uint32_t code = 0;
      int position = 0;
      for (int length = 1; length <= 16; length++) {
        table.offset[length] = position - (int)code;
        if (code + counts[length] > (1u << length)) return REASON_DAMAGED;
        for (int i = 0; i < counts[length]; i++, code++, position++) {
          if (length > FAST_BITS) continue;
          int free = FAST_BITS - length;
          std::fill_n(table.fast + (code << free), 1 << free, (uint16_t)(length << 8 | table.symbols[position]));
        }
        table.limit[length] = code << (16 - length);
        code <<= 1;
      }
      table.defined = true;
    }
    return REASON_NONE;
  }

  Reason readScan(int left) {
    if (!info.position) return REASON_DAMAGED;
    int count = nextByte();
    if (left != 4 + 2 * count) return REASON_DAMAGED;
    if (count != info.channels) return REASON_OTHER;  // one scan per color: very rare
    for (int i = 0; i < count; i++) {
      int id = nextByte(), numbers = nextByte();
      Component &component = components[i];
      if (id != component.id || numbers < 0) return REASON_DAMAGED;
      component.dc = numbers >> 4 & 3;
      component.ac = numbers & 3;
      if (!tables[0][component.dc].defined || !tables[1][component.ac].defined) return REASON_DAMAGED;
    }
    for (int i = 0; i < 3; i++) nextByte();
    clearBits();
    return REASON_NONE;
  }

  // ----- Blocks -----

  // Returns the next symbol, or -1 if the code doesn't exist. 9 bits or more are left afterwards.
  int nextSymbol(const Huffman &table) {
    fillBits();
    int fast = table.fast[bits >> (32 - FAST_BITS)];
    if (fast) {
      skipBits(fast >> 8);
      return fast & 0xFF;
    }
    uint32_t code = bits >> 16;
    for (int length = FAST_BITS + 1; length <= 16; length++) {
      if (code < table.limit[length]) {
        int position = (int)(code >> (16 - length)) + table.offset[length];
        skipBits(length);
        return table.symbols[position & 0xFF];
      }
    }
    return -1;
  }

  // Reads a signed number of 1 to 15 bits
  int nextNumber(int size) {
    fillBits();
    int value = bits >> (32 - size);
    skipBits(size);
    return value < 1 << (size - 1) ? value - (1 << size) + 1 : value;
  }

  static uint8_t toByte(int value) {
    return value < 0 ? 0 : value > 255 ? 255 : value;
  }

  bool decodeBlock(Component &component, bool eighth, uint8_t *out, int stride) {
    static const uint8_t ZIGZAG[64] = {
      0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
      35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
    const uint16_t *factors = quantization[component.quantization];
    int values[64];
    if (!eighth) memset(values, 0, sizeof(values));

    int size = nextSymbol(tables[0][component.dc]);
    if (size < 0 || size > 15) return false;
    if (size) component.previous += nextNumber(size);
    values[0] = component.previous * factors[0];

    bool flat = true;
    const Huffman &table = tables[1][component.ac];
    for (int i = 1; i < 64; i++) {
      int symbol = nextSymbol(table);
      if (symbol < 0) return false;
      size = symbol & 15;
      if (size == 0) {
        if (symbol != 0xF0) break;  // only zeros until the end of the block
        i += 15;
        continue;
      }
      i += symbol >> 4;
      if (i > 63) return false;
      int value = nextNumber(size);
      if (!eighth) values[ZIGZAG[i]] = value * factors[i];
      flat = false;
    }
    if (missing > 8) return false;  // the data ended too early

    if (eighth || flat) {
      uint8_t average = toByte(((values[0] + 4) >> 3) + 128);
      if (eighth) *out = average;
      else for (int y = 0; y < 8; y++) memset(out + y * stride, average, 8);
    } else {
      transform(values, out, stride);
    }
    return true;
  }

  // One dimension of the inverse cosine transform, with numbers multiplied by 4096
  struct Wave {
    int even[4], odd[4];

    Wave(const int *s, int step, int rounding) {
      int a = s[2 * step], b = s[6 * step];
      int c = (a + b) * 2217;
      int low = c - b * 7568, high = c + a * 3135;
      int sum = (s[0] + s[4 * step]) * 4096 + rounding, difference = (s[0] - s[4 * step]) * 4096 + rounding;
      even[0] = sum + high;
      even[1] = difference + low;
      even[2] = difference - low;
      even[3] = sum - high;

      int s1 = s[step], s3 = s[3 * step], s5 = s[5 * step], s7 = s[7 * step];
      int all = (s7 + s3 + s5 + s1) * 4816;
      int p1 = all - (s7 + s1) * 3686, p2 = all - (s5 + s3) * 10498;
      int p3 = (s7 + s3) * -8035, p4 = (s5 + s1) * -1598;
      odd[0] = s1 * 6149 + p1 + p4;
      odd[1] = s3 * 12586 + p2 + p3;
      odd[2] = s5 * 8410 + p2 + p4;
      odd[3] = s7 * 1223 + p1 + p3;
    }
  };

  static void transform(int *values, uint8_t *out, int stride) {
    for (int x = 0; x < 8; x++) {
      int *v = values + x;
      if (!(v[8] | v[16] | v[24] | v[32] | v[40] | v[48] | v[56])) {
        int value = v[0] * 4;
        for (int y = 0; y < 64; y += 8) v[y] = value;
        continue;
      }
      Wave wave(v, 8, 512);
      for (int i = 0; i < 4; i++) {
        v[i * 8] = (wave.even[i] + wave.odd[i]) >> 10;
        v[(7 - i) * 8] = (wave.even[i] - wave.odd[i]) >> 10;
      }
    }
    for (int y = 0; y < 8; y++, values += 8, out += stride) {
      Wave wave(values, 1, 65536 + (128 << 17));
      for (int i = 0; i < 4; i++) {
        out[i] = toByte((wave.even[i] + wave.odd[i]) >> 17);
        out[7 - i] = toByte((wave.even[i] - wave.odd[i]) >> 17);
      }
    }
  }

  void convertRow(const uint8_t *const *lines, int width, uint8_t *rgb) const {
    if (info.channels == 1) {
      for (int x = 0; x < width; x++, rgb += 3) rgb[0] = rgb[1] = rgb[2] = lines[0][x];
      return;
    }
    const int shift0 = components[0].shiftX, shift1 = components[1].shiftX, shift2 = components[2].shiftX;
    for (int x = 0; x < width; x++, rgb += 3) {
      int y = (lines[0][x >> shift0] << 16) + 32768;
      int blue = lines[1][x >> shift1] - 128, red = lines[2][x >> shift2] - 128;
      rgb[0] = toByte((y + 91881 * red) >> 16);
      rgb[1] = toByte((y - 22554 * blue - 46802 * red) >> 16);
      rgb[2] = toByte((y + 116130 * blue) >> 16);
    }
  }
};

#pragma GCC pop_options
