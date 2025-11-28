#include <pebble-utf8/pebble-utf8.h>
// Inline implementation lives in header; this unit ensures a translation unit exists.
uint8_t utf8_decode_byte(uint8_t byte, uint16_t *state, uint16_t *codep);
