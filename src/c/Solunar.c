#include <pebble.h>
#include "message_keys.auto.h"

#define FAST_TEST_MODE false

#define DIGIT_ROWS 7
#define DIGIT_COLS 5

static const uint8_t PIXEL_DIGITS[10][DIGIT_ROWS] = {
  // 0
  {
    0b01110,
    0b10001,
    0b10001,
    0b10001,
    0b10001,
    0b10001,
    0b01110,
  },
  // 1
  {
    0b00100,
    0b01100,
    0b10100,
    0b00100,
    0b00100,
    0b00100,
    0b11111,
  },
  // 2
  {
    0b01110,
    0b10001,
    0b00001,
    0b00110,
    0b01000,
    0b10000,
    0b11111,
  },
  // 3
  {
    0b11111,
    0b00001,
    0b00010,
    0b00110,
    0b00001,
    0b10001,
    0b01111,
  },
  // 4
  {
    0b00010,
    0b00110,
    0b01010,
    0b10010,
    0b11111,
    0b00010,
    0b00010,
  },
  // 5
  {
    0b11111,
    0b10000,
    0b10110,
    0b11001,
    0b00001,
    0b10001,
    0b01110,
  },
  // 6
  {
    0b00110,
    0b01000,
    0b10000,
    0b10110,
    0b11001,
    0b10001,
    0b01110,
  },
  // 7
  {
    0b11111,
    0b00001,
    0b00010,
    0b00010,
    0b00100,
    0b01000,
    0b01000,
  },
  // 8
  {
    0b01110,
    0b10001,
    0b10001,
    0b01110,
    0b10001,
    0b10001,
    0b01110,
  },
  // 9
  {
    0b01110,
    0b10001,
    0b10011,
    0b01101,
    0b00001,
    0b00010,
    0b01100,
  },
};

// Solar calculation constants (zero libm / double dependencies)
#define SOLAR_UNIX_J2000      946728000L
#define SOLAR_PI              3.14159265f
#define SOLAR_TWO_PI          6.28318530f
#define SOLAR_OBLIQUITY_DEG   23.4397f
#define SOLAR_ALTITUDE_DEG    (-0.833f)
#define SOLAR_J0              0.0009f
#define LOCATION_SCALE        1000000.0f
#define LOCATION_DELTA_E6     50000      // ~5 km persist write threshold

// Persistent storage keys
#define PERSIST_KEY_LEGACY_LAT_E6  1
#define PERSIST_KEY_LEGACY_LON_E6  2
#define PERSIST_KEY_LOCATION_V2    3

// Location refresh intervals (seconds)
#define SUN_REQUEST_INTERVAL_SEC         (6 * 60 * 60)
#define SUN_REQUEST_NO_LOC_RETRY_SEC     (15 * 60)

typedef struct {
  int32_t lat_e6;
  int32_t lon_e6;
} SavedLocation;

typedef struct {
  GRect full_bounds;
  int16_t basal_em;
  int16_t cell;
  int16_t step;
  int16_t digit_w;
  int16_t digit_h;
  int16_t digit_gap;
  int16_t row_gap;
  int16_t time_start_x;
  int16_t time_start_y;
  GRect weekday_frame;
  GRect date_frame;
  bool show_date;
  GPoint orbit_center;
  int16_t orbit_radius;
  int16_t circle_radius;
} WatchfaceLayout;

static Window *s_window;
static Layer *s_orbit_layer;
static Layer *s_time_layer;
static Layer *s_date_layer;
static GFont s_date_font;

static WatchfaceLayout s_layout;

static GColor s_time_color;
static bool s_is_dark_theme = false;
static bool s_theme_initialized = false;

static int32_t s_orbit_angle = 0;
static GPoint s_body_center = {0, 0};
static bool s_body_visible = false;
static bool s_body_is_moon = false;

static char s_hour_buffer[3];
static char s_minute_buffer[3];
static char s_weekday_buffer[8];
static char s_date_buffer[6];
static bool s_date_initialized = false;

static int s_sunrise_minutes = -1;
static int s_sunset_minutes = -1;
static int s_sunrise_tomorrow_minutes = -1;

static int32_t s_latitude_e6 = 0;
static int32_t s_longitude_e6 = 0;
static bool s_has_location = false;
static time_t s_last_sun_request = 0;

#if FAST_TEST_MODE
static time_t s_sim_time = 0;
#endif

// -----------------------------------------------------------------------------
// Fast zero-libm math helpers using PebbleOS ROM trig tables
// -----------------------------------------------------------------------------

static float prv_sin_deg(float deg) {
  const int32_t angle = (int32_t)(deg * ((float)TRIG_MAX_ANGLE / 360.0f));
  return (float)sin_lookup(angle) / (float)TRIG_MAX_RATIO;
}

static float prv_cos_deg(float deg) {
  const int32_t angle = (int32_t)(deg * ((float)TRIG_MAX_ANGLE / 360.0f));
  return (float)cos_lookup(angle) / (float)TRIG_MAX_RATIO;
}

static int32_t prv_round_i32(float x) {
  return (x >= 0.0f) ? (int32_t)(x + 0.5f) : (int32_t)(x - 0.5f);
}

static int32_t prv_abs_i32(int32_t x) {
  return (x < 0) ? -x : x;
}

static float prv_sqrtf(float x) {
  if (x <= 0.0f) {
    return 0.0f;
  }
  union {
    float f;
    uint32_t i;
  } u;
  u.f = x;
  u.i = 0x5f3759dfu - (u.i >> 1);
  float y = u.f;
  y = y * (1.5f - 0.5f * x * y * y);
  y = y * (1.5f - 0.5f * x * y * y);
  return x * y;
}

static float prv_acos_rad(float x) {
  if (x >= 1.0f) {
    return 0.0f;
  }
  if (x <= -1.0f) {
    return SOLAR_PI;
  }
  const bool neg = (x < 0.0f);
  const float ax = neg ? -x : x;
  float res = (((-0.0187293f * ax + 0.0742610f) * ax) - 0.2121144f) * ax + 1.5707288f;
  res *= prv_sqrtf(1.0f - ax);
  return neg ? (SOLAR_PI - res) : res;
}

static bool prv_calculate_sun_times_for_timestamp(
    time_t timestamp,
    float latitude_deg,
    float longitude_deg,
    int *out_sunrise_minutes,
    int *out_sunset_minutes) {
  const float d = (float)(timestamp - (time_t)SOLAR_UNIX_J2000) / (float)SECONDS_PER_DAY;
  const float lw_deg = -longitude_deg;
  const float lw_frac = lw_deg / 360.0f;
  const int32_t n = prv_round_i32(d - SOLAR_J0 - lw_frac);
  const float ds_frac = SOLAR_J0 + lw_frac;
  const float ds = (float)n + ds_frac;

  const float M_deg = 357.5291f + 0.98560028f * ds;
  const float C_deg = 1.9148f * prv_sin_deg(M_deg) +
                      0.0200f * prv_sin_deg(2.0f * M_deg) +
                      0.0003f * prv_sin_deg(3.0f * M_deg);
  const float L_deg = M_deg + C_deg + 102.9372f + 180.0f;

  const float sin_dec = prv_sin_deg(SOLAR_OBLIQUITY_DEG) * prv_sin_deg(L_deg);
  const float cos_dec = prv_sqrtf(1.0f - sin_dec * sin_dec);
  const float denom = prv_cos_deg(latitude_deg) * cos_dec;
  if (denom == 0.0f) {
    return false;
  }

  const float cos_w = (prv_sin_deg(SOLAR_ALTITUDE_DEG) - prv_sin_deg(latitude_deg) * sin_dec) / denom;
  if (cos_w >= 1.0f) {
    // Polar night
    if (out_sunrise_minutes) *out_sunrise_minutes = 0;
    if (out_sunset_minutes) *out_sunset_minutes = 0;
    return true;
  }
  if (cos_w <= -1.0f) {
    // Polar day
    if (out_sunrise_minutes) *out_sunrise_minutes = 0;
    if (out_sunset_minutes) *out_sunset_minutes = MINUTES_PER_DAY;
    return true;
  }

  const float w_frac = prv_acos_rad(cos_w) / SOLAR_TWO_PI;
  const float eq_time = 0.0053f * prv_sin_deg(M_deg) - 0.0069f * prv_sin_deg(2.0f * L_deg);
  const time_t base_ts = (time_t)SOLAR_UNIX_J2000 + (time_t)n * (time_t)SECONDS_PER_DAY;

  const time_t sunrise_time = base_ts + (time_t)prv_round_i32((ds_frac - w_frac + eq_time) * (float)SECONDS_PER_DAY);
  const time_t sunset_time = base_ts + (time_t)prv_round_i32((ds_frac + w_frac + eq_time) * (float)SECONDS_PER_DAY);

  if (out_sunrise_minutes) {
    struct tm *sunrise_tm = localtime(&sunrise_time);
    *out_sunrise_minutes = sunrise_tm ? (sunrise_tm->tm_hour * 60 + sunrise_tm->tm_min) : -1;
  }
  if (out_sunset_minutes) {
    struct tm *sunset_tm = localtime(&sunset_time);
    *out_sunset_minutes = sunset_tm ? (sunset_tm->tm_hour * 60 + sunset_tm->tm_min) : -1;
  }

  return true;
}

static void prv_recompute_sun_times_for_time(time_t now) {
  if (!s_has_location) {
    s_sunrise_minutes = -1;
    s_sunset_minutes = -1;
    s_sunrise_tomorrow_minutes = -1;
    return;
  }

  const float latitude = (float)s_latitude_e6 / LOCATION_SCALE;
  const float longitude = (float)s_longitude_e6 / LOCATION_SCALE;

  int sunrise_today = -1;
  int sunset_today = -1;
  if (prv_calculate_sun_times_for_timestamp(now, latitude, longitude, &sunrise_today, &sunset_today)) {
    s_sunrise_minutes = sunrise_today;
    s_sunset_minutes = sunset_today;
  }

  int sunrise_tomorrow = -1;
  if (prv_calculate_sun_times_for_timestamp(now + (time_t)SECONDS_PER_DAY, latitude, longitude,
                                            &sunrise_tomorrow, NULL)) {
    s_sunrise_tomorrow_minutes = sunrise_tomorrow;
  } else {
    s_sunrise_tomorrow_minutes = -1;
  }
}

// -----------------------------------------------------------------------------
// Responsive layout (Rectangular & Round / Pebble Round 2)
// -----------------------------------------------------------------------------

static void prv_compute_layout(void) {
  Layer *root = window_get_root_layer(s_window);
  const GRect full = layer_get_bounds(root);
#ifdef _PBL_API_EXISTS_layer_get_unobstructed_bounds
  const GRect unob = layer_get_unobstructed_bounds(root);
#else
  const GRect unob = full;
#endif
  const bool obstructed = (unob.size.h < full.size.h);

  s_layout.full_bounds = full;

  // Sweeping circle matches full screen width (on Pebble Round 2: 260px diameter = watchface size)
  const int16_t w = full.size.w;
  s_layout.orbit_center = GPoint(w / 2, (3 * w) / 2);
  s_layout.orbit_radius = w;
  s_layout.circle_radius = w / 2;

#if defined(PBL_ROUND)
  // Round display layout (Pebble Round 2: 260x260; also scales cleanly to 180x180)
  // Paired with pixel-perfect DotoRegular40Ttf (2x2 dots + 2x2 gaps, 26px ink height) on 260w.
  int16_t cell;
  int16_t gap;
  int16_t digit_gap;
  int16_t row_gap;
  if (w >= 240 && !obstructed) {
    cell = 8;
    gap = 3;
    digit_gap = 12;
    row_gap = 10;
  } else {
    cell = 6;
    gap = 2;
    digit_gap = 8;
    row_gap = 8;
  }
  const int16_t digit_w = DIGIT_COLS * cell + (DIGIT_COLS - 1) * gap;
  const int16_t digit_h = DIGIT_ROWS * cell + (DIGIT_ROWS - 1) * gap;
  const int16_t total_w = 2 * digit_w + digit_gap;
  const int16_t total_h = 2 * digit_h + row_gap;

  s_layout.basal_em = gap;
  s_layout.cell = cell;
  s_layout.step = cell + gap;
  s_layout.digit_w = digit_w;
  s_layout.digit_h = digit_h;
  s_layout.digit_gap = digit_gap;
  s_layout.row_gap = row_gap;
  s_layout.time_start_x = (w - total_w) / 2;
  s_layout.time_start_y = (unob.size.h - total_h) / 2;
  if (s_layout.time_start_y < 0) {
    s_layout.time_start_y = 0;
  }

  // Place weekday centered at 12 o'clock and date centered at 6 o'clock.
  // DotoRegular40Ttf (size=40): baseline=40, bitmap_top=27 -> top ink offset=13px, ink height=26px.
  // DotoRegular20Ttf (size=20): baseline=20, bitmap_top=14 -> top ink offset=6px,  ink height=14px.
  const int16_t font_box_h = (w >= 240) ? 44 : 24;
  const int16_t top_ink_offset = (w >= 240) ? 13 : 6;
  const int16_t ink_h = (w >= 240) ? 26 : 14;
  const int16_t top_band = s_layout.time_start_y;
  const int16_t top_ink_y = (top_band - ink_h) / 2 + 3;
  const int16_t bottom_ink_y = full.size.h - top_ink_y - ink_h;

  s_layout.weekday_frame = GRect(0, top_ink_y - top_ink_offset, w, font_box_h);
  s_layout.date_frame = GRect(0, bottom_ink_y - top_ink_offset, w, font_box_h);
  s_layout.show_date = !obstructed;
#else
  // Rectangular display layout (144x168 on aplite/basalt/diorite/flint, 200x228 on emery)
  int16_t basal_em = w / 60;
  if (basal_em < 1) {
    basal_em = 1;
  }
  const int16_t cell = 3 * basal_em;
  const int16_t gap = basal_em;
  const int16_t digit_w = DIGIT_COLS * cell + (DIGIT_COLS - 1) * gap;
  const int16_t digit_h = DIGIT_ROWS * cell + (DIGIT_ROWS - 1) * gap;
  const int16_t digit_gap = 4 * basal_em;
  const int16_t row_gap = 4 * basal_em;

  const int16_t total_w = 2 * digit_w + digit_gap;
  const int16_t total_h = 2 * digit_h + row_gap;
  const int16_t time_area_h = obstructed ? unob.size.h : w;

  s_layout.basal_em = basal_em;
  s_layout.cell = cell;
  s_layout.step = cell + gap;
  s_layout.digit_w = digit_w;
  s_layout.digit_h = digit_h;
  s_layout.digit_gap = digit_gap;
  s_layout.row_gap = row_gap;
  s_layout.time_start_x = (w - total_w) / 2;
  s_layout.time_start_y = (time_area_h - total_h) / 2;
  if (s_layout.time_start_y < 0) {
    s_layout.time_start_y = 0;
  }

  const int16_t margin = 4;
  const int16_t font_box_h = (w >= 200) ? 42 : 24;
  const int16_t bottom_y = full.size.h - font_box_h - margin;
  const int16_t half_w = w / 2 - margin;

  s_layout.weekday_frame = GRect(margin, bottom_y, half_w, font_box_h);
  s_layout.date_frame = GRect(w - half_w - margin, bottom_y, half_w, font_box_h);
  s_layout.show_date = !obstructed;
#endif

  if (s_date_layer) {
    layer_set_hidden(s_date_layer, !s_layout.show_date);
  }
}

// -----------------------------------------------------------------------------
// Rendering
// -----------------------------------------------------------------------------

static bool prv_circle_intersects_screen(GPoint center, int16_t radius) {
  const int16_t w = s_layout.full_bounds.size.w;
  const int16_t h = s_layout.full_bounds.size.h;

  if (center.x + radius < 0 || center.x - radius >= w ||
      center.y + radius < 0 || center.y - radius >= h) {
    return false;
  }

#if defined(PBL_ROUND)
  const int32_t dx = (int32_t)center.x - (w / 2);
  const int32_t dy = (int32_t)center.y - (h / 2);
  const int32_t max_dist = (int32_t)(w / 2) + (int32_t)radius;
  return (dx * dx + dy * dy) < (max_dist * max_dist);
#else
  return true;
#endif
}

static void prv_draw_digit(GContext *ctx, int digit, int16_t origin_x, int16_t origin_y) {
  if (digit < 0 || digit > 9) {
    return;
  }
  const int16_t cell = s_layout.cell;
  const int16_t step = s_layout.step;
  int16_t y = origin_y;

  for (int row = 0; row < DIGIT_ROWS; ++row) {
    const uint8_t row_bits = PIXEL_DIGITS[digit][row];
    int16_t x = origin_x;
    for (int col = 0; col < DIGIT_COLS; ++col) {
      if (row_bits & (1u << (DIGIT_COLS - 1 - col))) {
        graphics_fill_rect(ctx, GRect(x, y, cell, cell), 0, GCornerNone);
      }
      x += step;
    }
    y += step;
  }
}

static void prv_orbit_update_proc(Layer *layer, GContext *ctx) {
  if (!s_body_visible) {
    return;
  }

  const GColor body_color = s_body_is_moon
      ? GColorLightGray
      : PBL_IF_COLOR_ELSE(GColorIcterine, GColorLightGray);

  graphics_context_set_fill_color(ctx, body_color);
  graphics_fill_circle(ctx, s_body_center, s_layout.circle_radius);
}

static void prv_time_update_proc(Layer *layer, GContext *ctx) {
  graphics_context_set_fill_color(ctx, s_time_color);

  const int16_t x0 = s_layout.time_start_x;
  const int16_t x1 = x0 + s_layout.digit_w + s_layout.digit_gap;
  const int16_t y0 = s_layout.time_start_y;
  const int16_t y1 = y0 + s_layout.digit_h + s_layout.row_gap;

  prv_draw_digit(ctx, s_hour_buffer[0] - '0', x0, y0);
  prv_draw_digit(ctx, s_hour_buffer[1] - '0', x1, y0);
  prv_draw_digit(ctx, s_minute_buffer[0] - '0', x0, y1);
  prv_draw_digit(ctx, s_minute_buffer[1] - '0', x1, y1);
}

static void prv_date_update_proc(Layer *layer, GContext *ctx) {
  graphics_context_set_text_color(ctx, s_time_color);

#if defined(PBL_ROUND)
  graphics_draw_text(ctx, s_weekday_buffer, s_date_font, s_layout.weekday_frame,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  graphics_draw_text(ctx, s_date_buffer, s_date_font, s_layout.date_frame,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
#else
  graphics_draw_text(ctx, s_weekday_buffer, s_date_font, s_layout.weekday_frame,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  graphics_draw_text(ctx, s_date_buffer, s_date_font, s_layout.date_frame,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
#endif
}

// -----------------------------------------------------------------------------
// Theme, Orbit & Time State Updates
// -----------------------------------------------------------------------------

static void prv_apply_theme(bool dark) {
  if (s_theme_initialized && s_is_dark_theme == dark) {
    return;
  }
  s_is_dark_theme = dark;
  s_theme_initialized = true;
  s_time_color = dark ? GColorWhite : GColorBlack;

  if (s_window) {
    window_set_background_color(s_window, dark ? GColorBlack : GColorWhite);
  }
  if (s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
  if (s_date_layer && s_layout.show_date) {
    layer_mark_dirty(s_date_layer);
  }
}

static void prv_update_orbit_for_minutes(int current_minutes) {
  if (current_minutes < 0) {
    return;
  }

  int32_t angle = 0;
  const int sunrise = s_sunrise_minutes;
  const int sunset = s_sunset_minutes;
  const int sunrise_next = s_sunrise_tomorrow_minutes;

  if (sunrise < 0 || sunset < 0) {
    // Fallback 24h cycle: 06:00 sunrise (-90 deg), 12:00 noon (0 deg), 18:00 sunset (+90 deg)
    angle = ((int32_t)TRIG_MAX_ANGLE * current_minutes) / MINUTES_PER_DAY + (TRIG_MAX_ANGLE / 2);
  } else {
    bool is_day = false;
    if (sunrise < sunset) {
      is_day = (current_minutes >= sunrise) && (current_minutes < sunset);
    } else {
      is_day = (current_minutes >= sunrise) || (current_minutes < sunset);
    }

    if (is_day) {
      int span = sunset - sunrise;
      if (span < 0) span += MINUTES_PER_DAY;
      if (span == 0) span = 1;

      int elapsed = current_minutes - sunrise;
      if (elapsed < 0) elapsed += MINUTES_PER_DAY;

      const int32_t delta = ((int32_t)(TRIG_MAX_ANGLE / 2) * elapsed) / span;
      angle = -(TRIG_MAX_ANGLE / 4) + delta;
    } else {
      const int target_sunrise = (sunrise_next >= 0) ? sunrise_next : sunrise;
      int span = target_sunrise - sunset;
      if (span < 0) span += MINUTES_PER_DAY;
      if (span == 0) span = 1;

      int elapsed = current_minutes - sunset;
      if (elapsed < 0) elapsed += MINUTES_PER_DAY;

      const int32_t delta = ((int32_t)(TRIG_MAX_ANGLE / 2) * elapsed) / span;
      angle = (TRIG_MAX_ANGLE / 4) + delta;
    }
  }

  angle %= TRIG_MAX_ANGLE;
  if (angle < 0) {
    angle += TRIG_MAX_ANGLE;
  }
  s_orbit_angle = angle;

  const int32_t right_angle = TRIG_MAX_ANGLE / 4;
  const int32_t left_angle = (3 * TRIG_MAX_ANGLE) / 4;
  const bool sun_in_dark_arc = (angle >= right_angle) && (angle < left_angle);

  prv_apply_theme(sun_in_dark_arc);

  // Only the active celestial body (sun during day, moon during night) can intersect the screen.
  const int32_t active_angle = sun_in_dark_arc ? ((angle + TRIG_MAX_ANGLE / 2) % TRIG_MAX_ANGLE) : angle;
  const int32_t sinv = sin_lookup(active_angle);
  const int32_t cosv = cos_lookup(active_angle);

  const GPoint new_center = {
    .x = s_layout.orbit_center.x + (int16_t)(((int32_t)s_layout.orbit_radius * sinv) / TRIG_MAX_RATIO),
    .y = s_layout.orbit_center.y - (int16_t)(((int32_t)s_layout.orbit_radius * cosv) / TRIG_MAX_RATIO),
  };
  const bool new_visible = prv_circle_intersects_screen(new_center, s_layout.circle_radius);

  const bool changed = (new_visible != s_body_visible) ||
                       (new_visible && (new_center.x != s_body_center.x ||
                                        new_center.y != s_body_center.y ||
                                        sun_in_dark_arc != s_body_is_moon));

  s_body_center = new_center;
  s_body_visible = new_visible;
  s_body_is_moon = sun_in_dark_arc;

  if (changed && s_orbit_layer) {
    layer_mark_dirty(s_orbit_layer);
  }
}

static void prv_update_time_strings(const struct tm *tick_time, bool update_date) {
  strftime(s_hour_buffer, sizeof(s_hour_buffer), clock_is_24h_style() ? "%H" : "%I", tick_time);
  strftime(s_minute_buffer, sizeof(s_minute_buffer), "%M", tick_time);
  if (s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }

  if (update_date || !s_date_initialized) {
    strftime(s_weekday_buffer, sizeof(s_weekday_buffer), "%a", tick_time);
    for (size_t i = 0; s_weekday_buffer[i]; ++i) {
      if (s_weekday_buffer[i] >= 'a' && s_weekday_buffer[i] <= 'z') {
        s_weekday_buffer[i] -= ('a' - 'A');
      }
    }
    strftime(s_date_buffer, sizeof(s_date_buffer), "%m%d", tick_time);
    s_date_initialized = true;
    if (s_date_layer && s_layout.show_date) {
      layer_mark_dirty(s_date_layer);
    }
  }
}

// -----------------------------------------------------------------------------
// Persistence & AppMessage
// -----------------------------------------------------------------------------

static void prv_load_persisted_location(void) {
  SavedLocation saved;
  if (persist_exists(PERSIST_KEY_LOCATION_V2) &&
      persist_read_data(PERSIST_KEY_LOCATION_V2, &saved, sizeof(saved)) == (int)sizeof(saved)) {
    s_latitude_e6 = saved.lat_e6;
    s_longitude_e6 = saved.lon_e6;
    s_has_location = true;
    return;
  }

  // Migrate from v1.x separate keys if present
  if (persist_exists(PERSIST_KEY_LEGACY_LAT_E6) && persist_exists(PERSIST_KEY_LEGACY_LON_E6)) {
    s_latitude_e6 = persist_read_int(PERSIST_KEY_LEGACY_LAT_E6);
    s_longitude_e6 = persist_read_int(PERSIST_KEY_LEGACY_LON_E6);
    s_has_location = true;
    saved.lat_e6 = s_latitude_e6;
    saved.lon_e6 = s_longitude_e6;
    persist_write_data(PERSIST_KEY_LOCATION_V2, &saved, sizeof(saved));
  }
}

static void prv_handle_new_location(int32_t lat_e6, int32_t lon_e6) {
  const bool moved_significantly = !s_has_location ||
      prv_abs_i32(lat_e6 - s_latitude_e6) >= LOCATION_DELTA_E6 ||
      prv_abs_i32(lon_e6 - s_longitude_e6) >= LOCATION_DELTA_E6;

  s_latitude_e6 = lat_e6;
  s_longitude_e6 = lon_e6;
  s_has_location = true;
  s_last_sun_request = time(NULL);

  if (moved_significantly) {
    const SavedLocation saved = {
      .lat_e6 = s_latitude_e6,
      .lon_e6 = s_longitude_e6,
    };
    persist_write_data(PERSIST_KEY_LOCATION_V2, &saved, sizeof(saved));
  }

#if FAST_TEST_MODE
  const time_t now = (s_sim_time != 0) ? s_sim_time : time(NULL);
#else
  const time_t now = time(NULL);
#endif
  prv_recompute_sun_times_for_time(now);

  struct tm *current_time = localtime(&now);
  if (current_time) {
    prv_update_orbit_for_minutes(current_time->tm_hour * 60 + current_time->tm_min);
  }
}

static void prv_maybe_request_sun_data(time_t now) {
  if (!connection_service_peek_pebble_app_connection()) {
    return;
  }

  const time_t interval = s_has_location ? SUN_REQUEST_INTERVAL_SEC : SUN_REQUEST_NO_LOC_RETRY_SEC;
  if (s_last_sun_request != 0 && (now - s_last_sun_request) < interval) {
    return;
  }

  DictionaryIterator *iter = NULL;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) {
    return;
  }
  const int32_t request_value = 1;
  dict_write_int(iter, MESSAGE_KEY_RequestSunData, &request_value, sizeof(request_value), true);
  if (app_message_outbox_send() == APP_MSG_OK) {
    s_last_sun_request = now;
  }
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *lat = dict_find(iter, MESSAGE_KEY_LatitudeE6);
  Tuple *lon = dict_find(iter, MESSAGE_KEY_LongitudeE6);
  if (lat && lon) {
    prv_handle_new_location(lat->value->int32, lon->value->int32);
  }
}

// -----------------------------------------------------------------------------
// Tick & Unobstructed Area Handlers
// -----------------------------------------------------------------------------

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
#if FAST_TEST_MODE
  if (s_sim_time == 0) {
    s_sim_time = time(NULL);
  }
  const time_t now = s_sim_time;
  struct tm *current_time = localtime(&now);
  if (!current_time) {
    return;
  }
  prv_update_time_strings(current_time, true);
  prv_update_orbit_for_minutes(current_time->tm_hour * 60 + current_time->tm_min);
  s_sim_time += 15 * 60;
#else
  if (!tick_time) {
    return;
  }
  const bool day_changed = (units_changed & DAY_UNIT) != 0;
  if (day_changed) {
    prv_recompute_sun_times_for_time(time(NULL));
  }

  prv_update_time_strings(tick_time, day_changed);
  prv_update_orbit_for_minutes(tick_time->tm_hour * 60 + tick_time->tm_min);

  if (tick_time->tm_min == 0 || !s_has_location) {
    prv_maybe_request_sun_data(time(NULL));
  }
#endif
}

#ifdef _PBL_API_EXISTS_unobstructed_area_service_subscribe
static void prv_unobstructed_did_change(void *context) {
  prv_compute_layout();
  if (s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
  if (s_date_layer && s_layout.show_date) {
    layer_mark_dirty(s_date_layer);
  }
}
#endif

// -----------------------------------------------------------------------------
// Window Lifecycle
// -----------------------------------------------------------------------------

static ResHandle prv_date_font_resource(void) {
#if defined(PBL_PLATFORM_EMERY) || defined(PBL_PLATFORM_GABBRO)
  return resource_get_handle(RESOURCE_ID_DotoRegular40Ttf);
#else
  return resource_get_handle(RESOURCE_ID_DotoRegular20Ttf);
#endif
}

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds(window_layer);

  s_date_font = fonts_load_custom_font(prv_date_font_resource());

  s_orbit_layer = layer_create(bounds);
  layer_set_update_proc(s_orbit_layer, prv_orbit_update_proc);
  layer_add_child(window_layer, s_orbit_layer);

  s_time_layer = layer_create(bounds);
  layer_set_update_proc(s_time_layer, prv_time_update_proc);
  layer_add_child(window_layer, s_time_layer);

  s_date_layer = layer_create(bounds);
  layer_set_update_proc(s_date_layer, prv_date_update_proc);
  layer_add_child(window_layer, s_date_layer);

  prv_compute_layout();

#ifdef _PBL_API_EXISTS_unobstructed_area_service_subscribe
  UnobstructedAreaHandlers handlers = {
    .did_change = prv_unobstructed_did_change,
  };
  unobstructed_area_service_subscribe(handlers, NULL);
#endif

#if FAST_TEST_MODE
  s_sim_time = time(NULL);
  const time_t now = s_sim_time;
#else
  const time_t now = time(NULL);
#endif
  struct tm *current_time = localtime(&now);
  if (current_time) {
    prv_update_time_strings(current_time, true);
    prv_update_orbit_for_minutes(current_time->tm_hour * 60 + current_time->tm_min);
  }
}

static void prv_window_unload(Window *window) {
#ifdef _PBL_API_EXISTS_unobstructed_area_service_subscribe
  unobstructed_area_service_unsubscribe();
#endif
  layer_destroy(s_date_layer);
  layer_destroy(s_time_layer);
  layer_destroy(s_orbit_layer);
  fonts_unload_custom_font(s_date_font);
}

static void prv_init(void) {
  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = prv_window_load,
    .unload = prv_window_unload,
  });

  app_message_register_inbox_received(prv_inbox_received);
  app_message_open(64, 32);

  prv_load_persisted_location();
  prv_recompute_sun_times_for_time(time(NULL));
  // Let PKJS push location on its 'ready' event; avoid immediate startup outbox race.
  s_last_sun_request = time(NULL);

  window_stack_push(s_window, true);
#if FAST_TEST_MODE
  tick_timer_service_subscribe(SECOND_UNIT, prv_tick_handler);
#else
  tick_timer_service_subscribe(MINUTE_UNIT | HOUR_UNIT | DAY_UNIT, prv_tick_handler);
#endif
}

static void prv_deinit(void) {
  tick_timer_service_unsubscribe();
  window_destroy(s_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
}
