// Reads .txt and .epub files word by word.
//
// An EPUB is a ZIP file that contains one web page per chapter.
// The chapters of a text file are separated by the word "<New_Page>".
// The text is read little by little, so that books of any size work without PSRAM.
// Everything is converted to UTF-8.
//
// Not supported: EPUBs protected by DRM, ZIP64 (files over 4 GB).
#pragma once

#include <FS.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include "board.h"
#include "miniz.h"  // decompression, included in the ROM of the ESP32
#include "reason.h"

// ---------- Memory ----------

// A large block of memory, followed by a zero
struct Buffer {
  uint8_t *data = nullptr;
  size_t size = 0;

  Buffer() {}
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  ~Buffer() { clear(); }

  void clear() {
    heap_caps_free(data);
    data = nullptr;
    size = 0;
  }

  bool allocate(size_t newSize) {
    clear();
    data = (uint8_t *)heap_caps_malloc(newSize + 1, BIG_MEMORY);
    if (!data) return false;
    size = newSize;
    data[size] = 0;
    return true;
  }

  void swap(Buffer &other) {
    std::swap(data, other.data);
    std::swap(size, other.size);
  }
};

// ---------- Characters ----------

// Writes a character in UTF-8 and returns its length (1 to 4 bytes)
inline size_t writeUtf8(uint8_t *out, uint32_t c) {
  if (c < 0x80) {
    out[0] = c;
    return 1;
  }
  if (c < 0x800) {
    out[0] = 0xC0 | c >> 6;
    out[1] = 0x80 | (c & 63);
    return 2;
  }
  if (c < 0x10000) {
    out[0] = 0xE0 | c >> 12;
    out[1] = 0x80 | (c >> 6 & 63);
    out[2] = 0x80 | (c & 63);
    return 3;
  }
  out[0] = 0xF0 | c >> 18;
  out[1] = 0x80 | (c >> 12 & 63);
  out[2] = 0x80 | (c >> 6 & 63);
  out[3] = 0x80 | (c & 63);
  return 4;
}

// Reads a UTF-8 character and returns its length, or 0 if it is not valid
inline size_t readUtf8(const uint8_t *in, const uint8_t *end, uint32_t *c) {
  size_t length = in[0] < 0x80 ? 1 : in[0] >= 0xC2 && in[0] < 0xE0 ? 2 : (in[0] & 0xF0) == 0xE0 ? 3 : in[0] >= 0xF0 && in[0] < 0xF5 ? 4 : 0;
  if (length == 0 || (size_t)(end - in) < length) return 0;
  *c = length == 1 ? in[0] : in[0] & (0x7F >> length);
  for (size_t i = 1; i < length; i++) {
    if ((in[i] & 0xC0) != 0x80) return 0;
    *c = *c << 6 | (in[i] & 63);
  }
  return length;
}

// Characters 0x80 to 0x9F of Windows-1252; the next ones are the same as in Unicode
inline const uint16_t WINDOWS_1252[32] = {
  0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
  0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};

// Converts a text to UTF-8 if it is in UTF-16 or in Windows-1252 (old Western European files)
inline bool convertToUtf8(Buffer &text) {
  const uint8_t *in = text.data, *end = text.data + text.size;
  Buffer converted;
  uint8_t *out;

  bool littleEndian = text.size >= 2 && in[0] == 0xFF && in[1] == 0xFE;
  bool bigEndian = text.size >= 2 && in[0] == 0xFE && in[1] == 0xFF;
  if (littleEndian || bigEndian) {
    if (!converted.allocate(text.size / 2 * 3)) return false;
    out = converted.data;
    auto unit = [&](const uint8_t *p) -> uint32_t { return littleEndian ? p[0] | p[1] << 8 : p[0] << 8 | p[1]; };
    for (in += 2; in + 1 < end; in += 2) {
      uint32_t c = unit(in);
      if (c >= 0xD800 && c < 0xDC00 && in + 3 < end) {  // character made of two units
        c = 0x10000 + ((c - 0xD800) << 10) + ((unit(in + 2) - 0xDC00) & 0x3FF);
        in += 2;
      }
      out += writeUtf8(out, c);
    }
  } else {
    // A few damaged characters must not change the way the whole text is read
    size_t valid = 0, invalid = 0;
    while (in < end) {
      uint32_t c;
      size_t length = readUtf8(in, end, &c);
      if (length > 1) valid++;
      if (length == 0) invalid++;
      in += length ? length : 1;
    }
    if (invalid <= valid) return true;

    size_t accents = 0;
    for (in = text.data; in < end; in++) accents += *in >= 0x80;
    if (!converted.allocate(text.size + 2 * accents)) return false;
    out = converted.data;
    for (in = text.data; in < end; in++) out += writeUtf8(out, *in >= 0x80 && *in < 0xA0 ? WINDOWS_1252[*in - 0x80] : *in);
  }
  converted.size = out - converted.data;
  *out = 0;
  text.swap(converted);
  return true;
}

// Writes a character in a simple form that the fonts can show. Never longer than the character in UTF-8.
inline size_t writeSimplified(uint8_t *out, uint32_t c) {
  const char *text = nullptr;
  if (c < 0x20 || (c >= 0x7F && c <= 0xA0) || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000) {
    text = " ";
  } else if (c == 0xAD || (c >= 0x200B && c <= 0x200F) || c == 0x2060 || c == 0xFEFF || (c >= 0x300 && c < 0x370)) {
    text = "";  // invisible characters, such as optional hyphens, and separate accents
  } else {
    switch (c) {
      case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: text = "-"; break;
      case 0x2014: case 0x2015: text = "- "; break;  // long dash, often without spaces around it
      case 0x2018: case 0x2019: case 0x201A: case 0x2032: text = "'"; break;
      case 0x201C: case 0x201D: case 0x201E: case 0x2033: text = "\""; break;
      case 0x2026: text = "..."; break;
      case 0x2039: text = "<"; break;
      case 0x203A: text = ">"; break;
      case 0xFB00: text = "ff"; break;
      case 0xFB01: text = "fi"; break;
      case 0xFB02: text = "fl"; break;
      case 0xFB03: text = "ffi"; break;
      case 0xFB04: text = "ffl"; break;
    }
  }
  if (!text) return writeUtf8(out, c);
  size_t length = strlen(text);
  memcpy(out, text, length);
  return length;
}

// ---------- XML and HTML ----------

// Reads an entity such as "&eacute;" or "&#233;". Returns its length, or 0 if it is not one.
inline size_t readEntity(const char *in, const char *end, uint32_t *c) {
  static const char *const LATIN[96] = {  // characters 0xA0 to 0xFF
    "nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo", "not", "shy", "reg", "macr",
    "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot", "cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest",
    "Agrave", "Aacute", "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave", "Iacute", "Icirc", "Iuml",
    "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig",
    "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil", "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml",
    "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"};
  static const struct { const char *name; uint16_t c; } OTHERS[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
    {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161}, {"Yuml", 0x178},
    {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"ndash", 0x2013}, {"mdash", 0x2014},
    {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E},
    {"bull", 0x2022}, {"hellip", 0x2026}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"euro", 0x20AC}, {"trade", 0x2122}};

  const char *stop = in + 1;
  while (stop < end && stop - in < 12 && *stop != ';') stop++;
  if (stop >= end || *stop != ';') return 0;
  std::string name(in + 1, stop);
  size_t length = stop + 1 - in;

  if (name[0] == '#') {
    bool hexadecimal = name[1] == 'x' || name[1] == 'X';
    const char *digits = name.c_str() + (hexadecimal ? 2 : 1);
    char *last;
    if (!isxdigit((uint8_t)*digits)) return 0;
    unsigned long value = strtoul(digits, &last, hexadecimal ? 16 : 10);
    if (*last) return 0;
    *c = value < 0x110000 ? value : '?';
    return length;
  }
  for (const auto &other : OTHERS) {
    if (name == other.name) {
      *c = other.c;
      return length;
    }
  }
  for (int i = 0; i < 96; i++) {
    if (name == LATIN[i]) {
      *c = 0xA0 + i;
      return length;
    }
  }
  return 0;
}

struct Tag {
  std::string name;  // in lowercase, without prefix: "item" for <opf:item>
  bool closing = false;
  const char *start = nullptr, *end = nullptr;  // from "<" to after ">"

  // Reads the tag that starts at "in". An unfinished tag goes on until the end of the text.
  void read(const char *in, const char *textEnd) {
    start = in++;
    closing = in < textEnd && *in == '/';
    if (closing) in++;
    name.clear();
    for (; in < textEnd && !isspace((uint8_t)*in) && *in != '/' && *in != '>'; in++) {
      if (*in == ':') name.clear();
      else if (name.size() < 32) name += tolower((uint8_t)*in);
    }
    char quote = 0;
    for (; in < textEnd; in++) {  // a value can contain ">"
      if (quote) {
        if (*in == quote) quote = 0;
      } else if (*in == '"' || *in == '\'') {
        quote = *in;
      } else if (*in == '>') {
        in++;
        break;
      }
    }
    end = in;
  }

  // Value of an attribute, or "" if there is none
  std::string attribute(const char *wanted) const {
    const char *in = start;
    while (in < end && !isspace((uint8_t)*in)) in++;
    while (in < end) {
      while (in < end && (isspace((uint8_t)*in) || *in == '/')) in++;
      const char *nameStart = in;
      while (in < end && !isspace((uint8_t)*in) && *in != '=' && *in != '>') in++;
      std::string found(nameStart, in);
      while (in < end && isspace((uint8_t)*in)) in++;
      if (in >= end || *in == '>') break;
      if (*in != '=') continue;
      in++;
      while (in < end && isspace((uint8_t)*in)) in++;
      if (in >= end || (*in != '"' && *in != '\'')) break;
      char quote = *in++;
      std::string value;
      while (in < end && *in != quote) {
        uint32_t c;
        size_t length = *in == '&' ? readEntity(in, end, &c) : 0;
        if (length) {
          uint8_t bytes[4];
          value.append((char *)bytes, writeUtf8(bytes, c));
          in += length;
        } else {
          value += *in++;
        }
      }
      if (in < end) in++;
      if (found == wanted) return value;
    }
    return "";
  }
};

inline const char *findText(const char *in, const char *end, const char *wanted) {
  return std::search(in, end, wanted, wanted + strlen(wanted));
}

// Position after a comment or a similar block that starts at "in", or nullptr if there is none
inline const char *skipComment(const char *in, const char *end) {
  size_t left = end - in;
  const char *close = left >= 4 && !memcmp(in, "<!--", 4) ? "-->" : left >= 2 && !memcmp(in, "<?", 2) ? "?>" : nullptr;
  if (!close) return nullptr;
  return std::min(findText(in, end, close) + strlen(close), end);
}

// Calls action(tag) for each opening tag of an XML file
template<typename Action>
void forEachTag(const Buffer &xml, Action action) {
  const char *in = (const char *)xml.data, *end = in + xml.size;
  Tag tag;
  while ((in = std::find(in, end, '<')) < end) {
    const char *next = skipComment(in, end);
    if (!next) {
      tag.read(in, end);
      if (!tag.closing) action(tag);
      next = tag.end;
    }
    in = next;
  }
}

// Tags that can be in the middle of a word; the others separate words
inline bool isInlineTag(const std::string &name) {
  static const char *const NAMES[] = {"a", "abbr", "acronym", "b", "bdi", "bdo", "big", "cite", "code", "del", "dfn", "em", "font", "i",
                                      "ins", "kbd", "mark", "q", "s", "samp", "small", "span", "strike", "strong", "sub", "sup", "tt", "u", "var", "wbr"};
  for (const char *other : NAMES) {
    if (name == other) return true;
  }
  return false;
}

// ---------- Streams ----------

inline Reason fail(Reason reason, const std::string &details) {
  errorDetails = details.c_str();
  return reason;
}

inline Reason memoryFailure(size_t size) {
  return fail(REASON_MEMORY, "Needs " + std::to_string(size / 1024) + " KB" + MEMORY_HINT);
}

// Reads a part of a file from its start to its end, and decompresses it if needed
class ByteStream {
public:
  Reason error = REASON_NONE;

  ByteStream() {}
  ByteStream(const ByteStream &) = delete;
  ByteStream &operator=(const ByteStream &) = delete;
  ~ByteStream() {
    heap_caps_free(input);
    heap_caps_free(window);
    heap_caps_free(decompressor);
  }

  Reason open(File &source, size_t start, size_t size, bool isCompressed) {
    file = &source;
    left = size;
    compressed = isCompressed;
    finished = false;
    error = REASON_NONE;
    next = end = inputNext = inputEnd = nullptr;
    windowPosition = 0;
    // The SD card is much faster with this kind of memory
    if (!input) input = (uint8_t *)heap_caps_malloc(INPUT_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!input) return error = memoryFailure(INPUT_SIZE);
    if (compressed) {
      if (!window) window = (uint8_t *)heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_8BIT);
      if (!decompressor) decompressor = (tinfl_decompressor *)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_8BIT);
      if (!window || !decompressor) return error = memoryFailure(TINFL_LZ_DICT_SIZE + sizeof(tinfl_decompressor));
      tinfl_init(decompressor);
    }
    if (!file->seek(start)) return error = fail(REASON_READ, "Cannot go to byte " + std::to_string(start));
    return REASON_NONE;
  }

  // Returns the next byte, or -1 at the end or if something failed: see "error"
  int read() {
    if (next == end && !refill()) return -1;
    return *next++;
  }

private:
  static const size_t INPUT_SIZE = 8 * 1024;

  File *file = nullptr;
  size_t left = 0;  // bytes of the file that are not read yet
  bool compressed = false, finished = true;
  uint8_t *input = nullptr, *window = nullptr;
  const uint8_t *inputNext = nullptr, *inputEnd = nullptr;
  tinfl_decompressor *decompressor = nullptr;
  size_t windowPosition = 0;
  const uint8_t *next = nullptr, *end = nullptr;  // bytes that are ready

  bool readInput() {
    size_t wanted = std::min(INPUT_SIZE, left);
    size_t n = file->read(input, wanted);
    if (n == 0 || n > wanted) {
      error = fail(REASON_READ, std::to_string(left) + " bytes cannot be read");
      return false;
    }
    left -= n;
    inputNext = input;
    inputEnd = input + n;
    return true;
  }

  bool refill() {
    if (error != REASON_NONE || finished) return false;
    if (!compressed) {
      finished = left == 0;
      if (finished || !readInput()) return false;
      next = inputNext;
      end = inputEnd;
      return true;
    }
    while (!finished) {
      if (inputNext == inputEnd && left > 0 && !readInput()) return false;
      size_t used = inputEnd - inputNext, written = TINFL_LZ_DICT_SIZE - windowPosition;
      tinfl_status status = tinfl_decompress(decompressor, inputNext, &used, window, window + windowPosition, &written,
                                             left > 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0);
      inputNext += used;
      next = window + windowPosition;
      end = next + written;
      windowPosition = (windowPosition + written) % TINFL_LZ_DICT_SIZE;
      finished = status == TINFL_STATUS_DONE;
      if (status < TINFL_STATUS_DONE || (status == TINFL_STATUS_NEEDS_MORE_INPUT && left == 0)) {
        error = fail(REASON_DAMAGED, "Decompression, code " + std::to_string((int)status));
        return false;
      }
      if (written > 0) return true;
    }
    return false;
  }
};

// Reads the words of a text, or of a web page without its tags
class TextStream {
public:
  static const size_t MAX_WORD = 100;  // bytes; the screen cannot show more
  ByteStream bytes;

  // To call once "bytes" is open
  void begin(bool isWebPage) {
    isHtml = isWebPage;
    byteCount = characterCount = 0;
    encoding = UTF_8;
    int first = peekByte(0), second = peekByte(1);
    if (first == 0xFF && second == 0xFE) encoding = UTF_16_LITTLE;
    if (first == 0xFE && second == 0xFF) encoding = UTF_16_BIG;
  }

  // Finds the next group of characters without spaces. Returns false at the end.
  bool readToken(std::string &token) {
    token.clear();
    uint8_t text[4];
    size_t length;
    while (nextText(text, &length)) {
      bool separator = length > 0 && text[length - 1] == ' ';  // always the last character
      if (separator) length--;
      if (token.size() + length <= MAX_WORD) token.append((const char *)text, length);
      if (separator && !token.empty()) return true;
    }
    return !token.empty();
  }

private:
  static const uint32_t END = 0xFFFFFFFF;
  static const int AHEAD = 16;  // characters that can be examined in advance

  enum { UTF_8, UTF_16_LITTLE, UTF_16_BIG } encoding = UTF_8;
  bool isHtml = false;
  int waitingBytes[4];
  int byteCount = 0;
  uint32_t characters[AHEAD];  // circular
  int firstCharacter = 0, characterCount = 0;

  int peekByte(int i) {
    while (byteCount <= i) waitingBytes[byteCount++] = bytes.read();
    return waitingBytes[i];
  }

  void skipBytes(int count) {
    byteCount -= count;
    for (int i = 0; i < byteCount; i++) waitingBytes[i] = waitingBytes[i + count];
  }

  uint32_t peekUnit(int i) {
    int a = peekByte(i), b = peekByte(i + 1);
    if (a < 0 || b < 0) return END;
    return encoding == UTF_16_LITTLE ? a | b << 8 : a << 8 | b;
  }

  uint32_t decodeCharacter() {
    if (encoding != UTF_8) {
      uint32_t c = peekUnit(0);
      if (c == END) return END;
      if (c >= 0xD800 && c < 0xDC00) {  // character made of two units
        uint32_t second = peekUnit(2);
        if (second >= 0xDC00 && second < 0xE000) {
          skipBytes(4);
          return 0x10000 + ((c - 0xD800) << 10) + (second - 0xDC00);
        }
      }
      skipBytes(2);
      return c >= 0xD800 && c < 0xE000 ? '?' : c;
    }

    int first = peekByte(0);
    if (first < 0) return END;
    if (first >= 0x80) {
      uint8_t in[4];
      int available = 0;
      while (available < 4 && peekByte(available) >= 0) {
        in[available] = peekByte(available);
        available++;
      }
      uint32_t c;
      size_t length = readUtf8(in, in + available, &c);
      if (length) {
        skipBytes(length);
        return c;
      }
    }
    skipBytes(1);
    // What is not valid in UTF-8 comes from Windows-1252 (old Western European files)
    return first >= 0x80 && first < 0xA0 ? WINDOWS_1252[first - 0x80] : first;
  }

  uint32_t peek(int i = 0) {
    while (characterCount <= i) {
      characters[(firstCharacter + characterCount) % AHEAD] = decodeCharacter();
      characterCount++;
    }
    return characters[(firstCharacter + i) % AHEAD];
  }

  uint32_t take() {
    uint32_t c = peek();
    firstCharacter = (firstCharacter + 1) % AHEAD;
    characterCount--;
    return c;
  }

  void skip(int count) {
    while (count-- > 0) take();
  }

  // "wanted" is in lowercase, and has at most AHEAD characters
  bool startsWith(const char *wanted) {
    for (int i = 0; wanted[i]; i++) {
      uint32_t c = peek(i);
      if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
      if (c != (uint8_t)wanted[i]) return false;
    }
    return true;
  }

  void skipAfter(const char *wanted) {
    while (peek() != END && !startsWith(wanted)) take();
    if (peek() != END) skip(strlen(wanted));
  }

  // Skips a tag, and what it contains if that must not be shown. Returns true if it separates words.
  bool skipTag() {
    take();
    bool closing = peek() == '/';
    if (closing) take();
    std::string name;
    for (uint32_t c = peek(); c != END && c != '/' && c != '>' && c > ' '; c = peek()) {
      if (c == ':') name.clear();
      else if (name.size() < 32) name += c < 0x80 ? tolower(c) : '?';
      take();
    }
    uint32_t quote = 0, last = 0;
    while (peek() != END) {  // a value can contain ">"
      uint32_t c = take();
      if (quote) {
        if (c == quote) quote = 0;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '>') {
        break;
      }
      last = c;
    }
    bool hidden = name == "head" || name == "script" || name == "style" || name == "svg";
    if (hidden && !closing && last != '/') {
      skipAfter(("</" + name).c_str());
      skipAfter(">");
    }
    return !isInlineTag(name);
  }

  // Gives the next character in a simple form: 0 to 4 bytes, where only the last one can be a space
  bool nextText(uint8_t *out, size_t *length) {
    uint32_t c = peek();
    if (c == END) return false;
    if (isHtml && c == '<') {
      *length = 0;
      if (startsWith("<!--")) skipAfter("-->");
      else if (startsWith("<?")) skipAfter("?>");
      else if (startsWith("<![cdata[")) skip(9);
      else if (skipTag()) out[(*length)++] = ' ';
      return true;
    }
    if (isHtml && c == '&') {
      char entity[13];
      int size = 0;
      for (; size < 13 && peek(size) < 0x80; size++) entity[size] = peek(size);
      size_t used = readEntity(entity, entity + size, &c);
      skip(used ? used : 1);
    } else {
      take();
    }
    *length = writeSimplified(out, c);
    return true;
  }
};

// ---------- Book ----------

class Book {
public:
  // Returns REASON_NONE if it worked
  Reason open(File &bookFile, bool isEpub) {
    file = &bookFile;
    if (isEpub) return openEpub();

    // The whole text is read once to count its chapters
    chapterCount = 1;
    Reason reason = openText();
    std::string token;
    while (reason == REASON_NONE && text.readToken(token)) chapterCount += token == PAGE_MARK;
    if (reason == REASON_NONE) reason = text.bytes.error;
    if (reason == REASON_NONE) reason = openText();
    chapter = 1;
    return reason;
  }

  // Finds the next word. Returns false at the end of the book, or if something failed: see "error".
  bool nextWord(std::string &result) {
    result.clear();
    std::string token;
    while (true) {
      while (readToken(token)) {
        if (chapters.empty() && token == PAGE_MARK) {  // only in text files; never shown
          chapter++;
          if (result.empty()) continue;
          return true;
        }
        // A punctuation mark alone is shown with the word that it belongs to, such as "- Hello" or "Hello !"
        if (!result.empty()) result += ' ';
        result += token;
        if (isOpening(token) && result.size() <= 8) continue;
        while (readToken(token)) {
          if (!isClosing(token) || result.size() >= TextStream::MAX_WORD) {
            waiting.swap(token);  // it belongs to the next word
            break;
          }
          result += ' ';
          result += token;
        }
        return true;
      }
      if (!result.empty()) return true;
      error = text.bytes.error;
      if (error != REASON_NONE || chapter >= chapters.size()) return false;
      error = openInZip(chapters[chapter++], text.bytes);
      if (error != REASON_NONE) return false;
      text.begin(true);
    }
  }

  // Chapter of the last word found, from 1 to getChapterCount()
  int getChapter() const { return chapter; }
  int getChapterCount() const { return chapterCount; }

  Reason error = REASON_NONE;

private:
  static constexpr const char *PAGE_MARK = "<New_Page>";

  File *file = nullptr;
  TextStream text;      // the text file, or the current chapter
  std::string waiting;  // token to read again, if any
  Buffer directory;     // list of the files inside the ZIP
  std::vector<std::string> chapters;  // names of the files inside the ZIP, in reading order
  size_t chapter = 0;   // number of the current one, which is also the position of the next one in the list
  size_t chapterCount = 0;

  // ----- Words -----

  Reason openText() {
    Reason reason = text.bytes.open(*file, 0, file->size(), false);
    if (reason == REASON_NONE) text.begin(false);
    return reason;
  }

  bool readToken(std::string &token) {
    if (waiting.empty()) return text.readToken(token);
    token.swap(waiting);
    waiting.clear();
    return true;
  }

  static bool isOpening(const std::string &token) {
    static const char *const MARKS[] = {"-", "\xC2\xAB", "(", "[", "\xC2\xBF", "\xC2\xA1"};  // with « ¿ ¡
    for (const char *mark : MARKS) {
      if (token == mark) return true;
    }
    return false;
  }

  static bool isClosing(const std::string &token) {
    for (size_t i = 0; i < token.size(); i++) {
      if (token.compare(i, 2, "\xC2\xBB") == 0) i++;  // »
      else if (!strchr("?!:;,.%)]\"", token[i])) return false;
    }
    return true;
  }

  // ----- Files -----

  Reason readFile(size_t start, size_t size, Buffer &out) {
    ByteStream bytes;
    Reason reason = bytes.open(*file, start, size, false);
    return reason == REASON_NONE ? readAll(bytes, size, out) : reason;
  }

  static Reason readAll(ByteStream &bytes, size_t size, Buffer &out) {
    if (!out.allocate(size)) return memoryFailure(size);
    for (size_t i = 0; i < size; i++) {
      int byte = bytes.read();
      if (byte < 0) return bytes.error != REASON_NONE ? bytes.error : fail(REASON_DAMAGED, "Ends after " + std::to_string(i) + " bytes");
      out.data[i] = byte;
    }
    return REASON_NONE;
  }

  // ----- ZIP -----

  static uint32_t number16(const uint8_t *p) { return p[0] | p[1] << 8; }
  static uint32_t number32(const uint8_t *p) { return number16(p) | number16(p + 2) << 16; }

  Reason openZip() {
    // The position of the directory is in a record at the end, which can be followed by a comment
    const size_t RECORD = 22;
    size_t fileSize = file->size();
    if (fileSize < RECORD) return fail(REASON_NOT_EPUB, std::to_string(fileSize) + " bytes");
    for (size_t comment : {1000, 65535}) {  // the longest one is almost never needed
      size_t tailSize = std::min(fileSize, RECORD + comment);
      Buffer tail;
      Reason reason = readFile(fileSize - tailSize, tailSize, tail);
      if (reason != REASON_NONE) return reason;
      for (size_t i = tailSize - RECORD + 1; i-- > 0;) {
        const uint8_t *record = tail.data + i;
        if (memcmp(record, "PK\5\6", 4)) continue;
        size_t size = number32(record + 12), start = number32(record + 16);
        if (start > fileSize || size > fileSize - start) continue;
        tail.clear();
        return readFile(start, size, directory);
      }
    }
    return fail(REASON_NOT_EPUB, "No ZIP directory");
  }

  // Description of a file inside the ZIP, or nullptr if there is none
  const uint8_t *findInZip(const std::string &name) const {
    const size_t HEADER = 46;
    for (size_t i = 0; i + HEADER <= directory.size;) {
      const uint8_t *entry = directory.data + i;
      if (memcmp(entry, "PK\1\2", 4)) break;
      size_t nameSize = number16(entry + 28);
      if (nameSize > directory.size - i - HEADER) break;
      if (nameSize == name.size() && !memcmp(entry + HEADER, name.data(), nameSize)) return entry;
      i += HEADER + nameSize + number16(entry + 30) + number16(entry + 32);
    }
    return nullptr;
  }

  // Extracts a small file of the ZIP
  Reason readZip(const std::string &name, Buffer &out) {
    out.clear();
    ByteStream bytes;
    Reason reason = openInZip(name, bytes);
    return reason == REASON_NONE ? readAll(bytes, number32(findInZip(name) + 24), out) : reason;
  }

  // Prepares the reading of a file of the ZIP
  Reason openInZip(const std::string &name, ByteStream &bytes) {
    const uint8_t *entry = findInZip(name);
    if (!entry) return fail(REASON_DAMAGED, "Missing: " + name);
    int method = number16(entry + 10);
    size_t packedSize = number32(entry + 20), start = number32(entry + 42);
    if (number16(entry + 8) & 1) return fail(REASON_PROTECTED, "Encrypted ZIP");
    if (method != 0 && method != 8) return fail(REASON_OTHER, "ZIP method " + std::to_string(method));

    Buffer header;
    Reason reason = readFile(start, 30, header);
    if (reason != REASON_NONE) return reason;
    start += 30 + number16(header.data + 26) + number16(header.data + 28);
    size_t fileSize = file->size();
    if (memcmp(header.data, "PK\3\4", 4) || start > fileSize || packedSize > fileSize - start) return fail(REASON_DAMAGED, name);
    return bytes.open(*file, start, packedSize, method == 8);
  }

  // ----- EPUB -----

  // Full name of a file, from a link relative to "folder" (which is empty or ends with "/")
  std::string resolveLink(const std::string &folder, std::string link) const {
    link = link.substr(0, link.find('#'));
    std::string decoded;  // "%20" -> " "
    for (size_t i = 0; i < link.size(); i++) {
      if (link[i] == '%' && i + 2 < link.size() && isxdigit((uint8_t)link[i + 1]) && isxdigit((uint8_t)link[i + 2])) {
        decoded += (char)strtol(link.substr(i + 1, 2).c_str(), nullptr, 16);
        i += 2;
      } else {
        decoded += link[i];
      }
    }
    std::string name = normalizePath(folder + decoded);
    std::string rawName = normalizePath(folder + link);
    return !findInZip(name) && findInZip(rawName) ? rawName : name;
  }

  // "a/../b/./c" -> "b/c"
  static std::string normalizePath(const std::string &path) {
    std::vector<std::string> parts;
    for (size_t start = 0; start <= path.size();) {
      size_t slash = std::min(path.find('/', start), path.size());
      std::string part = path.substr(start, slash - start);
      start = slash + 1;
      if (part == "..") {
        if (!parts.empty()) parts.pop_back();
      } else if (!part.empty() && part != ".") {
        parts.push_back(part);
      }
    }
    std::string result;
    for (const std::string &part : parts) result += (result.empty() ? "" : "/") + part;
    return result;
  }

  Reason openEpub() {
    Reason reason = openZip();
    if (reason != REASON_NONE) return reason;

    // Fonts are often encrypted in books without protection, but with other methods
    Buffer xml;
    if (findInZip("META-INF/encryption.xml")) {
      reason = readZip("META-INF/encryption.xml", xml);
      if (reason != REASON_NONE) return reason;
      const char *data = (const char *)xml.data, *end = data + xml.size;
      if (findText(data, end, "xmlenc#aes") != end) return fail(REASON_PROTECTED, "DRM");
    }

    // This file has a fixed name, and gives the name of the one that describes the book
    if (!findInZip("META-INF/container.xml")) return fail(REASON_NOT_EPUB, "No META-INF/container.xml");
    reason = readZip("META-INF/container.xml", xml);
    if (reason != REASON_NONE) return reason;
    if (!convertToUtf8(xml)) return memoryFailure(xml.size);
    std::string package;
    forEachTag(xml, [&](const Tag &tag) {
      if (tag.name == "rootfile" && package.empty()) package = tag.attribute("full-path");
    });
    package = resolveLink("", package);

    reason = readZip(package, xml);
    if (reason != REASON_NONE) return reason;
    if (!convertToUtf8(xml)) return memoryFailure(xml.size);
    std::string folder = package.substr(0, package.rfind('/') + 1);  // rfind() + 1 is 0 without "/"
    std::map<std::string, std::string> pages;  // identifier -> link
    forEachTag(xml, [&](const Tag &tag) {
      if (tag.name == "item") {
        std::string type = tag.attribute("media-type");
        bool isPage = type.find("html") != std::string::npos;
        bool isContents = (" " + tag.attribute("properties") + " ").find(" nav ") != std::string::npos;
        if (isPage && !isContents) pages[tag.attribute("id")] = tag.attribute("href");
      } else if (tag.name == "itemref") {  // always after the items
        auto page = pages.find(tag.attribute("idref"));
        if (page != pages.end()) chapters.push_back(resolveLink(folder, page->second));
      }
    });
    if (chapters.empty()) return fail(REASON_NO_TEXT, "No chapters in " + package);
    chapterCount = chapters.size();
    return REASON_NONE;
  }
};
