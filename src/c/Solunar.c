#include <pebble.h>
#include <math.h>
#include "message_keys.auto.h"
#include <ctype.h>
#include <string.h>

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
  }
};

static Window *s_window;
static Layer *s_time_layer;
static Layer *s_date_layer;
static Layer *s_orbit_layer;
static int32_t s_orbit_angle;
static GFont s_date_font;
static GColor s_time_color;
static char s_hour_buffer[3];
static char s_minute_buffer[3];
static char s_weekday_buffer[10];
static char s_date_buffer[8];
static int s_sunrise_minutes = -1;
static int s_sunset_minutes = -1;
static int s_sunrise_tomorrow_minutes = -1;
static int32_t s_latitude_e6 = 0;
static int32_t s_longitude_e6 = 0;
static bool s_has_location = false;
static time_t s_last_sun_request = 0;
static bool s_orbit_initialized = false;
#if FAST_TEST_MODE
static time_t s_sim_time = 0;
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_PI_2
#define M_PI_2 1.57079632679489661923
#endif

#define DEG_TO_RAD (M_PI / 180.0)
#define OBLIQUITY (DEG_TO_RAD * 23.4397)
#define J1970 2440588.0
#define J2000 2451545.0
#define J0 0.0009
#define SOLAR_ALTITUDE_DEG (-0.833)
#define PERSIST_KEY_LATITUDE_E6 1
#define PERSIST_KEY_LONGITUDE_E6 2
#define LOCATION_SCALE 1000000.0
#define SUN_REQUEST_INTERVAL_MIN 60

static void prv_update_theme(void) {
  const int32_t right_angle = TRIG_MAX_ANGLE / 4;
  const int32_t left_angle = (3 * TRIG_MAX_ANGLE) / 4;
  const bool sun_in_dark_arc = (s_orbit_angle >= right_angle) && (s_orbit_angle < left_angle);

  window_set_background_color(s_window, sun_in_dark_arc ? GColorBlack : GColorWhite);
  s_time_color = sun_in_dark_arc ? GColorWhite : GColorBlack;
  if(s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
  if(s_date_layer) {
    layer_mark_dirty(s_date_layer);
  }
}

static void prv_update_time(struct tm *tick_time) {
  if(clock_is_24h_style()) {
    strftime(s_hour_buffer, sizeof(s_hour_buffer), "%H", tick_time);
  } else {
    strftime(s_hour_buffer, sizeof(s_hour_buffer), "%I", tick_time);
  }
  strftime(s_minute_buffer, sizeof(s_minute_buffer), "%M", tick_time);
  strftime(s_weekday_buffer, sizeof(s_weekday_buffer), "%a", tick_time);
  for(size_t i = 0; s_weekday_buffer[i]; ++i) {
    s_weekday_buffer[i] = (char)toupper((unsigned char)s_weekday_buffer[i]);
  }
  strftime(s_date_buffer, sizeof(s_date_buffer), "%m%d", tick_time);
  if(s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
  if(s_date_layer) {
    layer_mark_dirty(s_date_layer);
  }
}

static int16_t prv_basal_em_for_width(int16_t width) {
  const int16_t em = width / 60;
  return (em < 1) ? 1 : em;
}

static void prv_get_digit_dimensions(int16_t basal_em, GSize *out_size) {
  const int16_t cell = 3 * basal_em;
  const int16_t gap = basal_em;
  out_size->w = DIGIT_COLS * cell + (DIGIT_COLS - 1) * gap;
  out_size->h = DIGIT_ROWS * cell + (DIGIT_ROWS - 1) * gap;
}

static void prv_draw_digit(GContext *ctx, int digit, GPoint origin, int16_t basal_em) {
  if(digit < 0 || digit > 9) {
    return;
  }
  const int16_t cell = 3 * basal_em;
  const int16_t gap = basal_em;
  for(int row = 0; row < DIGIT_ROWS; ++row) {
    const uint8_t row_bits = PIXEL_DIGITS[digit][row];
    for(int col = 0; col < DIGIT_COLS; ++col) {
      if(row_bits & (1 << (DIGIT_COLS - 1 - col))) {
        const int16_t x = origin.x + col * (cell + gap);
        const int16_t y = origin.y + row * (cell + gap);
        graphics_fill_rect(ctx, GRect(x, y, cell, cell), 0, GCornerNone);
      }
    }
  }
}

static void prv_orbit_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  const int16_t w = bounds.size.w;

  const GPoint orbit_center = GPoint(w / 2, (3 * w) / 2);
  const int16_t orbit_radius = w;
  const int16_t circle_radius = w / 2;

  const int32_t sinv = sin_lookup(s_orbit_angle);
  const int32_t cosv = cos_lookup(s_orbit_angle);

  GPoint circle_center = {
    .x = orbit_center.x + (int16_t)((int32_t)orbit_radius * sinv / TRIG_MAX_RATIO),
    .y = orbit_center.y - (int16_t)((int32_t)orbit_radius * cosv / TRIG_MAX_RATIO)
  };
  GPoint opposite_center = {
    .x = orbit_center.x - (int16_t)((int32_t)orbit_radius * sinv / TRIG_MAX_RATIO),
    .y = orbit_center.y + (int16_t)((int32_t)orbit_radius * cosv / TRIG_MAX_RATIO)
  };

  graphics_context_set_fill_color(ctx, PBL_IF_COLOR_ELSE(GColorPastelYellow, GColorLightGray));
  graphics_fill_circle(ctx, circle_center, circle_radius);
  graphics_context_set_fill_color(ctx, GColorLightGray);
  graphics_fill_circle(ctx, opposite_center, circle_radius);
}

static void prv_time_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  const int16_t basal_em = prv_basal_em_for_width(bounds.size.w);
  const int16_t digit_gap = 4 * basal_em;
  const int16_t row_gap = 4 * basal_em;

  graphics_context_set_fill_color(ctx, s_time_color);

  GSize digit_size = GSizeZero;
  prv_get_digit_dimensions(basal_em, &digit_size);

  const int hour_digits = (int)strlen(s_hour_buffer);
  const int minute_digits = (int)strlen(s_minute_buffer);

  const int16_t hour_width = hour_digits * digit_size.w + (hour_digits - 1) * digit_gap;
  const int16_t minute_width = minute_digits * digit_size.w + (minute_digits - 1) * digit_gap;

  const int16_t total_height = 2 * digit_size.h + row_gap;
  int16_t start_y = (bounds.size.h - total_height) / 2;
  if(start_y < 0) {
    start_y = 0;
  }

  int16_t hour_start_x = (bounds.size.w - hour_width) / 2;
  int16_t minute_start_x = (bounds.size.w - minute_width) / 2;

  for(int i = 0; i < hour_digits; ++i) {
    const int digit = s_hour_buffer[i] - '0';
    const int16_t x = hour_start_x + i * (digit_size.w + digit_gap);
    prv_draw_digit(ctx, digit, GPoint(x, start_y), basal_em);
  }

  const int16_t minute_y = start_y + digit_size.h + row_gap;
  for(int i = 0; i < minute_digits; ++i) {
    const int digit = s_minute_buffer[i] - '0';
    const int16_t x = minute_start_x + i * (digit_size.w + digit_gap);
    prv_draw_digit(ctx, digit, GPoint(x, minute_y), basal_em);
  }
}

static void prv_date_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  const int16_t margin = 4;
  const int16_t y_bottom = bounds.size.h - margin;

  graphics_context_set_text_color(ctx, s_time_color);

  GRect measure = GRect(0, 0, bounds.size.w, bounds.size.h);
  GSize weekday_size = graphics_text_layout_get_content_size(s_weekday_buffer, s_date_font, measure,
                                                             GTextOverflowModeWordWrap, GTextAlignmentLeft);
  GSize date_size = graphics_text_layout_get_content_size(s_date_buffer, s_date_font, measure,
                                                          GTextOverflowModeWordWrap, GTextAlignmentRight);

  int16_t weekday_y = y_bottom - weekday_size.h;
  int16_t date_y = y_bottom - date_size.h;

  GRect weekday_frame = GRect(margin, weekday_y, bounds.size.w / 2 - 2 * margin, weekday_size.h);
  int16_t date_x = bounds.size.w - date_size.w - margin;
  if(date_x < 0) {
    date_x = 0;
  }
  GRect date_frame = GRect(date_x, date_y, date_size.w, date_size.h);

  graphics_draw_text(ctx, s_weekday_buffer, s_date_font, weekday_frame, GTextOverflowModeWordWrap,
                     GTextAlignmentLeft, NULL);
  graphics_draw_text(ctx, s_date_buffer, s_date_font, date_frame, GTextOverflowModeWordWrap,
                     GTextAlignmentRight, NULL);
}

static double prv_to_julian(time_t t) {
  return (double)t / SECONDS_PER_DAY - 0.5 + J1970;
}

static time_t prv_from_julian(double j) {
  return (time_t)((j + 0.5 - J1970) * SECONDS_PER_DAY);
}

static double prv_sqrt(double x) {
  if(x <= 0.0) {
    return 0.0;
  }
  double guess = (x > 1.0) ? x : 1.0;
  for(int i = 0; i < 6; ++i) {
    guess = 0.5 * (guess + x / guess);
  }
  return guess;
}

static double prv_asin(double x) {
  if(x > 1.0) {
    x = 1.0;
  } else if(x < -1.0) {
    x = -1.0;
  }
  const double abs_x = fabs(x);
  const double c1 = 1.5707288;
  const double c2 = -0.2121144;
  const double c3 = 0.0742610;
  const double c4 = -0.0187293;
  const double res = M_PI_2 - prv_sqrt(1.0 - abs_x) * (c1 + abs_x * (c2 + abs_x * (c3 + c4 * abs_x)));
  return x >= 0 ? res : -res;
}

static double prv_acos(double x) {
  return M_PI_2 - prv_asin(x);
}

static double prv_julian_cycle(double d, double lw) {
  return round(d - J0 - lw / (2.0 * M_PI));
}

static double prv_approx_transit(double Ht, double lw, double n) {
  return J0 + (Ht + lw) / (2.0 * M_PI) + n;
}

static double prv_solar_mean_anomaly(double d) {
  return DEG_TO_RAD * (357.5291 + 0.98560028 * d);
}

static double prv_ecliptic_longitude(double M) {
  const double C = DEG_TO_RAD * (1.9148 * sin(M) + 0.02 * sin(2 * M) + 0.0003 * sin(3 * M));
  const double P = DEG_TO_RAD * 102.9372;
  return M + C + P + M_PI;
}

static double prv_declination(double L, double b) {
  return prv_asin(sin(b) * cos(OBLIQUITY) + cos(b) * sin(OBLIQUITY) * sin(L));
}

static double prv_hour_angle(double h, double phi, double d) {
  const double numerator = sin(h) - sin(phi) * sin(d);
  const double denominator = cos(phi) * cos(d);
  double value = numerator / denominator;
  if(value < -1.0) {
    value = -1.0;
  } else if(value > 1.0) {
    value = 1.0;
  }
  return prv_acos(value);
}

static double prv_solar_transit(double ds, double M, double L) {
  return J2000 + ds + 0.0053 * sin(M) - 0.0069 * sin(2 * L);
}

static bool prv_calculate_sun_times_for_timestamp(
    time_t timestamp,
    double latitude_deg,
    double longitude_deg,
    int *out_sunrise_minutes,
    int *out_sunset_minutes) {

  const double lw = DEG_TO_RAD * -longitude_deg;
  const double phi = DEG_TO_RAD * latitude_deg;
  const double d = prv_to_julian(timestamp) - J2000;
  const double n = prv_julian_cycle(d, lw);
  const double ds = prv_approx_transit(0, lw, n);
  const double M = prv_solar_mean_anomaly(ds);
  const double L = prv_ecliptic_longitude(M);
  const double dec = prv_declination(L, 0);
  const double w = prv_hour_angle(DEG_TO_RAD * SOLAR_ALTITUDE_DEG, phi, dec);

  if(isnan(w)) {
    return false;
  }

  const double Jrise = prv_solar_transit(prv_approx_transit(-w, lw, n), M, L);
  const double Jset = prv_solar_transit(prv_approx_transit(w, lw, n), M, L);

  const time_t sunrise_time = prv_from_julian(Jrise);
  const time_t sunset_time = prv_from_julian(Jset);

  if(out_sunrise_minutes) {
    struct tm *sunrise_tm = localtime(&sunrise_time);
    *out_sunrise_minutes = sunrise_tm ? sunrise_tm->tm_hour * 60 + sunrise_tm->tm_min : -1;
  }

  if(out_sunset_minutes) {
    struct tm *sunset_tm = localtime(&sunset_time);
    *out_sunset_minutes = sunset_tm ? sunset_tm->tm_hour * 60 + sunset_tm->tm_min : -1;
  }

  return true;
}

static void prv_recompute_sun_times_now(void) {
  if(!s_has_location) {
    s_sunrise_minutes = -1;
    s_sunset_minutes = -1;
    return;
  }

  const time_t now = time(NULL);
  struct tm *time_info = localtime(&now);
  if(!time_info) {
    return;
  }

  const double latitude = (double)s_latitude_e6 / LOCATION_SCALE;
  const double longitude = (double)s_longitude_e6 / LOCATION_SCALE;

  int sunrise_today = -1;
  int sunset_today = -1;
  if(prv_calculate_sun_times_for_timestamp(now, latitude, longitude, &sunrise_today, &sunset_today)) {
    s_sunrise_minutes = sunrise_today;
    s_sunset_minutes = sunset_today;
  }

  const time_t tomorrow_time = now + (time_t)SECONDS_PER_DAY;
  int sunrise_tomorrow = -1;
  int sunset_unused = -1;
  if(prv_calculate_sun_times_for_timestamp(tomorrow_time, latitude, longitude, &sunrise_tomorrow, &sunset_unused)) {
    s_sunrise_tomorrow_minutes = sunrise_tomorrow;
  } else {
    s_sunrise_tomorrow_minutes = -1;
  }
}

static void prv_handle_new_location(int32_t lat_e6, int32_t lon_e6) {
  s_latitude_e6 = lat_e6;
  s_longitude_e6 = lon_e6;
  s_has_location = true;
  persist_write_int(PERSIST_KEY_LATITUDE_E6, s_latitude_e6);
  persist_write_int(PERSIST_KEY_LONGITUDE_E6, s_longitude_e6);
  prv_recompute_sun_times_now();
}

static void prv_load_persisted_location(void) {
  if(persist_exists(PERSIST_KEY_LATITUDE_E6) && persist_exists(PERSIST_KEY_LONGITUDE_E6)) {
    s_latitude_e6 = persist_read_int(PERSIST_KEY_LATITUDE_E6);
    s_longitude_e6 = persist_read_int(PERSIST_KEY_LONGITUDE_E6);
    s_has_location = true;
  }
}

static void prv_request_sun_data(void) {
  DictionaryIterator *iter = NULL;
  if(app_message_outbox_begin(&iter) != APP_MSG_OK) {
    return;
  }
  const int32_t request_value = 1;
  dict_write_int(iter, MESSAGE_KEY_RequestSunData, &request_value, sizeof(request_value), true);
  app_message_outbox_send();
  s_last_sun_request = time(NULL);
}

static void prv_maybe_request_sun_data(void) {
  const time_t now = time(NULL);
  if(s_last_sun_request == 0 || (now - s_last_sun_request) >= SUN_REQUEST_INTERVAL_MIN * 60) {
    prv_request_sun_data();
  }
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *lat = dict_find(iter, MESSAGE_KEY_LatitudeE6);
  Tuple *lon = dict_find(iter, MESSAGE_KEY_LongitudeE6);
  if(lat && lon) {
    prv_handle_new_location(lat->value->int32, lon->value->int32);
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Inbox dropped: %d", reason);
}

static void prv_outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox failed: %d", reason);
}

static void prv_outbox_sent(DictionaryIterator *iter, void *context) {
  // No-op
}

static void prv_update_orbit_angle_for_minutes(int current_minutes) {
  if(current_minutes < 0) {
    return;
  }

  int32_t angle = 0;
  const int sunrise = s_sunrise_minutes;
  const int sunset = s_sunset_minutes;
  int sunrise_next = s_sunrise_tomorrow_minutes;
  if(sunrise_next < 0 && sunrise >= 0) {
    sunrise_next = sunrise + MINUTES_PER_DAY;
  }

  if(sunrise >= 0 && sunset >= 0) {
    const bool is_day = (current_minutes >= sunrise) && (current_minutes < sunset);
    if(is_day) {
      int span = sunset - sunrise;
      if(span <= 0) span = 1;
      const int elapsed = current_minutes - sunrise;
      const int32_t half_circle = TRIG_MAX_ANGLE / 2;
      const int32_t delta = (int32_t)((int64_t)half_circle * elapsed / span);
      angle = -TRIG_MAX_ANGLE / 4 + delta;
    } else {
      int night_start = sunset;
      int night_end = sunrise_next;
      if(night_end <= night_start) {
        night_end += MINUTES_PER_DAY;
      }

      int span = night_end - night_start;
      if(span <= 0) span = 1;

      int elapsed = current_minutes - night_start;
      if(elapsed < 0) {
        elapsed += MINUTES_PER_DAY;
      }

      const int32_t half_circle = TRIG_MAX_ANGLE / 2;
      const int32_t delta = (int32_t)((int64_t)half_circle * elapsed / span);
      angle = TRIG_MAX_ANGLE / 4 + delta;
    }
  } else {
    angle = (int32_t)((int64_t)TRIG_MAX_ANGLE * current_minutes / MINUTES_PER_DAY);
  }

  angle %= TRIG_MAX_ANGLE;
  if(angle < 0) {
    angle += TRIG_MAX_ANGLE;
  }
  s_orbit_angle = angle;
  s_orbit_initialized = true;
  prv_update_theme();
  layer_mark_dirty(s_orbit_layer);
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
#if FAST_TEST_MODE
  if(s_sim_time == 0) {
    s_sim_time = time(NULL);
  }
  time_t now = s_sim_time;
#else
  time_t now = time(NULL);
#endif
  struct tm *current_time = localtime(&now);
  if(!current_time) {
    return;
  }

  prv_update_time(current_time);

  int current_minutes = current_time->tm_hour * 60 + current_time->tm_min;

#if FAST_TEST_MODE
  prv_update_orbit_angle_for_minutes(current_minutes);
#else
  if(!s_orbit_initialized || (current_time->tm_min % 15) == 0) {
    prv_update_orbit_angle_for_minutes(current_minutes);
  }
#endif

  prv_maybe_request_sun_data();
#if FAST_TEST_MODE
  s_sim_time += 15 * 60;
#endif
}

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(window_layer);

  s_orbit_layer = layer_create(bounds);
  layer_set_update_proc(s_orbit_layer, prv_orbit_update_proc);
  layer_add_child(window_layer, s_orbit_layer);

  const bool wide_screen = bounds.size.w >= 200;
  ResHandle date_font_handle = resource_get_handle(wide_screen ? RESOURCE_ID_DotoRegular40Ttf
                                                               : RESOURCE_ID_DotoRegular20Ttf);
  s_date_font = fonts_load_custom_font(date_font_handle);

  s_time_layer = layer_create(GRect(0, 0, bounds.size.w, bounds.size.w));
  layer_set_update_proc(s_time_layer, prv_time_update_proc);
  layer_add_child(window_layer, s_time_layer);

  s_date_layer = layer_create(bounds);
  layer_set_update_proc(s_date_layer, prv_date_update_proc);
  layer_add_child(window_layer, s_date_layer);

#if FAST_TEST_MODE
  s_sim_time = time(NULL);
  time_t now = s_sim_time;
#else
  time_t now = time(NULL);
#endif
  struct tm *current_time = localtime(&now);
  if(current_time) {
    prv_update_time(current_time);
    const int current_minutes = current_time->tm_hour * 60 + current_time->tm_min;
    prv_update_orbit_angle_for_minutes(current_minutes);
  }
}

static void prv_window_unload(Window *window) {
  layer_destroy(s_time_layer);
  layer_destroy(s_date_layer);
  fonts_unload_custom_font(s_date_font);
  layer_destroy(s_orbit_layer);
}

static void prv_init(void) {
  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = prv_window_load,
    .unload = prv_window_unload,
  });

  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);
  app_message_register_outbox_sent(prv_outbox_sent);
  app_message_open(128, 128);

  prv_load_persisted_location();
  prv_recompute_sun_times_now();
  prv_maybe_request_sun_data();

  window_stack_push(s_window, true);
#if FAST_TEST_MODE
  tick_timer_service_subscribe(SECOND_UNIT, prv_tick_handler);
#else
  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_handler);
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
