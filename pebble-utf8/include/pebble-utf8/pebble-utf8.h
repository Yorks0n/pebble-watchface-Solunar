#pragma once
#include <pebble.h>

// Minimal UTF-8 decoder sufficient for ASCII digits/colon.
// Returns 0 when a code point has been fully decoded.
static inline uint8_t utf8_decode_byte(uint8_t byte, uint16_t *state, uint16_t *codep) {
  if((byte & 0x80) == 0) {
    *codep = byte;
    *state = 0;
    return 0;
  }
  // Unsupported multibyte sequences fall back to replacement character.
  *codep = 0xfffd;
  *state = 0;
  return 0;
}
