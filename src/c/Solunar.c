#include <pebble.h>
#include <pebble-fctx/ffont.h>
#include <pebble-fctx/fctx.h>

static Window *s_window;
static Layer *s_time_layer;
static Layer *s_date_layer;
static Layer *s_orbit_layer;
static int32_t s_orbit_angle;
static FFont *s_time_font;
static GFont s_date_font;
static GColor s_time_color;
static char s_hour_buffer[3];
static char s_minute_buffer[3];
static char s_weekday_buffer[10];
static char s_date_buffer[8];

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
  strftime(s_date_buffer, sizeof(s_date_buffer), "%m %d", tick_time);
  if(s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
  if(s_date_layer) {
    layer_mark_dirty(s_date_layer);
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

  graphics_context_set_fill_color(ctx, GColorPastelYellow);
  graphics_fill_circle(ctx, circle_center, circle_radius);
  graphics_context_set_fill_color(ctx, GColorLightGray);
  graphics_fill_circle(ctx, opposite_center, circle_radius);
}

static void prv_time_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  const int16_t half_w = bounds.size.w / 2;

  FContext fctx;
  fctx_init_context(&fctx, ctx);
  fctx_set_text_em_height(&fctx, s_time_font, 100);
  fctx_set_fill_color(&fctx, s_time_color);
  const int16_t shift_x = FIXED_TO_INT(fctx_string_width(&fctx, "0", s_time_font)) / 10;

  fctx_begin_fill(&fctx);
  fctx_set_offset(&fctx, FPointI(half_w + shift_x, half_w - 4));
  fctx_draw_string(&fctx, s_hour_buffer, s_time_font, GTextAlignmentCenter, FTextAnchorBaseline);

  fctx_set_offset(&fctx, FPointI(half_w + shift_x, half_w + 4));
  fctx_draw_string(&fctx, s_minute_buffer, s_time_font, GTextAlignmentCenter, FTextAnchorTop);
  fctx_end_fill(&fctx);
  fctx_deinit_context(&fctx);
}

static void prv_date_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  const int16_t y_bottom = bounds.size.h - 4;

  graphics_context_set_text_color(ctx, s_time_color);

  GRect measure = GRect(0, 0, bounds.size.w, bounds.size.h);
  GSize weekday_size = graphics_text_layout_get_content_size(s_weekday_buffer, s_date_font, measure,
                                                             GTextOverflowModeWordWrap, GTextAlignmentLeft);
  GSize date_size = graphics_text_layout_get_content_size(s_date_buffer, s_date_font, measure,
                                                          GTextOverflowModeWordWrap, GTextAlignmentRight);

  int16_t weekday_y = y_bottom - weekday_size.h;
  int16_t date_y = y_bottom - date_size.h;

  GRect weekday_frame = GRect(4, weekday_y, bounds.size.w / 2 - 8, weekday_size.h);
  GRect date_frame = GRect(bounds.size.w / 2, date_y, bounds.size.w / 2 - 4, date_size.h);

  graphics_draw_text(ctx, s_weekday_buffer, s_date_font, weekday_frame, GTextOverflowModeWordWrap,
                     GTextAlignmentLeft, NULL);
  graphics_draw_text(ctx, s_date_buffer, s_date_font, date_frame, GTextOverflowModeWordWrap,
                     GTextAlignmentRight, NULL);
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  prv_update_time(tick_time);

  s_orbit_angle = TRIG_MAX_ANGLE * tick_time->tm_sec / 60;
  prv_update_theme();
  layer_mark_dirty(s_orbit_layer);
  if(s_time_layer) {
    layer_mark_dirty(s_time_layer);
  }
}

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(window_layer);

  s_orbit_layer = layer_create(bounds);
  layer_set_update_proc(s_orbit_layer, prv_orbit_update_proc);
  layer_add_child(window_layer, s_orbit_layer);

  s_time_font = ffont_create_from_resource(RESOURCE_ID_FFONT_DOTO_BOLD);
  s_date_font = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_DotoRegular40Ttf));

  s_time_layer = layer_create(GRect(0, 0, bounds.size.w, bounds.size.w));
  layer_set_update_proc(s_time_layer, prv_time_update_proc);
  layer_add_child(window_layer, s_time_layer);

  s_date_layer = layer_create(bounds);
  layer_set_update_proc(s_date_layer, prv_date_update_proc);
  layer_add_child(window_layer, s_date_layer);

  time_t now = time(NULL);
  struct tm *current_time = localtime(&now);
  prv_update_time(current_time);
  s_orbit_angle = TRIG_MAX_ANGLE * current_time->tm_sec / 60;
  prv_update_theme();
}

static void prv_window_unload(Window *window) {
  layer_destroy(s_time_layer);
  ffont_destroy(s_time_font);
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

  window_stack_push(s_window, true);
  tick_timer_service_subscribe(SECOND_UNIT, prv_tick_handler);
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
