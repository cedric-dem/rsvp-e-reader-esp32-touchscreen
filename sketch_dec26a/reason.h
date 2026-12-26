// Why a file could not be shown
#pragma once

#include <Arduino.h>

// The explanations are in LANGUAGES, in the same order
enum Reason {
  REASON_READ, REASON_NOT_JPEG, REASON_PROGRESSIVE, REASON_LAYOUT, REASON_CMYK,
  REASON_DAMAGED, REASON_MEMORY, REASON_VIDEO_SIZE, REASON_NO_FRAME, REASON_OTHER,
  REASON_NOT_EPUB, REASON_PROTECTED, REASON_NO_TEXT, REASON_COUNT,
  REASON_NONE = REASON_COUNT  // it worked
};

inline String errorDetails;  // technical details about the last error
