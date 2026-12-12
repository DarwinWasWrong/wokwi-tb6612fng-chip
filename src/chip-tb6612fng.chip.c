// TB6612FNG dual H-bridge - Wokwi custom chip
// For docs and examples see: https://docs.wokwi.com/chips-api/getting-started
//
// SPDX-License-Identifier: MIT
// Copyright 2026 Darwin WasWrong
//
// Pins (must match tb6612fng.chip.json), named as on the common breakout boards:
//   PWMA AIN1 AIN2 -> AO1 AO2   (channel A)
//   PWMB BIN1 BIN2 -> BO1 BO2   (channel B)
//   STBY, VM, VCC, GND
//
// Truth table (Toshiba TB6612FNG datasheet), per channel:
//   STBY = L                     -> OFF (outputs high impedance)      "standby"
//   IN1 = H, IN2 = H             -> short brake (OUT1 = OUT2 = L)
//   IN1 = H, IN2 = L, PWM = H    -> CW:  OUT1 = H, OUT2 = L           "forward"
//   IN1 = L, IN2 = H, PWM = H    -> CCW: OUT1 = L, OUT2 = H           "reverse"
//   IN1 != IN2, PWM = L          -> short brake
//   IN1 = L, IN2 = L             -> stop (outputs high impedance)
//
// So with PWM the motor is driven during the high part of each cycle and
// short-braked during the low part (unlike the L298N, which coasts). The
// outputs are analog levels: the driven output gives VM-drop x duty (the
// average voltage the motor sees), the other output 0 V. That is what the
// motor chip (wokwi-motor-chip) measures. Brake, stop and standby give 0 V on
// both outputs: on the TB6612 a short brake pulls both outputs LOW, so the
// motor chip shows it as stopped; this chip's own display shows the brake.
//
// PWMA / PWMB can be driven with analogWrite / ledc, or held HIGH / LOW with
// digitalWrite. A steady level is detected by a watchdog timer (no edges for
// PWM_TIMEOUT_NS) and treated as 100 % / 0 %.
//
// All logic inputs have pull-downs, as on the real chip (STBY unconnected =
// standby, so STBY must be driven HIGH or wired to VCC).
//
// Attribute / control "supplyVoltage" (default 12 V) is the motor supply VM.
// Attribute / control "voltageDrop"   (default 0.5 V) is the loss across the
// MOSFET bridge. Output at 100 % duty = supplyVoltage - voltageDrop.
//
// Display (80 x 60): the breakout board with the chip, a STBY LED (green =
// running, off = standby) and per channel an LED + level bar:
//   green = forward, yellow = reverse, red = short brake, off = stop,
//   blue LED = standby.

#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>

#define DEFAULT_SUPPLY_V 12.0f        // VM
#define DEFAULT_DROP_V    0.5f        // typical MOSFET bridge loss at moderate current
#define WATCHDOG_US     10000         // watchdog period: 10 ms
#define PWM_TIMEOUT_NS  50000000ULL   // no PWM edge for 50 ms => steady level

enum { ST_STOP = 0, ST_FWD = 1, ST_REV = -1, ST_BRAKE = 2, ST_STANDBY = 3, ST_NONE = -2 };

typedef struct rgba { uint8_t r, g, b, a; } rgba_t;

struct chip_state;

typedef struct {
  struct chip_state *chip;
  uint8_t side;              // 0 = channel A (left), 1 = channel B (right)
  const char *name;
  pin_t pwm, in1, in2, out1, out2;

  bool     have_rise, have_fall;
  uint64_t last_rise, last_fall, last_edge;
  uint64_t high_ns, low_ns;

  int   duty;       // 0..100 %
  int   last_duty;  // last value written to the outputs
  float last_v;     // last usable supply voltage used
  int   last_state; // ST_*, ST_NONE = nothing written yet
} channel_t;

typedef struct chip_state {
  channel_t a, b;
  pin_t stby, vm, vcc, gnd;
  uint32_t supply_attr, drop_attr;
  buffer_t framebuffer;
  uint32_t fb_w, fb_h;
  int8_t   stby_drawn;       // -1 = not drawn yet
  timer_t  watchdog;
} chip_state_t;

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static const rgba_t C_PCB      = { 0x5A, 0x2D, 0x8C, 0xFF };   // purple breakout
static const rgba_t C_PCB_EDGE = { 0x34, 0x16, 0x56, 0xFF };
static const rgba_t C_BLACK    = { 0x14, 0x14, 0x14, 0xFF };
static const rgba_t C_IC_TOP   = { 0x26, 0x26, 0x26, 0xFF };
static const rgba_t C_LEG      = { 0xB4, 0xB4, 0xB4, 0xFF };
static const rgba_t C_GOLD     = { 0xC8, 0xA0, 0x30, 0xFF };
static const rgba_t C_WHITE    = { 0xF0, 0xF0, 0xF0, 0xFF };
static const rgba_t C_CAP      = { 0xA0, 0x78, 0x40, 0xFF };
static const rgba_t C_LED_OFF  = { 0x40, 0x40, 0x40, 0xFF };
static const rgba_t C_BAR_BG   = { 0x28, 0x28, 0x28, 0xFF };
static const rgba_t C_FWD      = { 0x30, 0xE8, 0x30, 0xFF };
static const rgba_t C_REV      = { 0xFF, 0xC8, 0x00, 0xFF };
static const rgba_t C_BRAKE    = { 0xFF, 0x20, 0x20, 0xFF };
static const rgba_t C_STANDBY  = { 0x40, 0x80, 0xFF, 0xFF };

#define BAR_TOP 14
#define BAR_H   28

static void px(struct chip_state *c, int x, int y, rgba_t col) {
  if (x < 0 || y < 0 || (uint32_t)x >= c->fb_w || (uint32_t)y >= c->fb_h) return;
  buffer_write(c->framebuffer, ((uint32_t)y * c->fb_w + (uint32_t)x) * 4, &col, 4);
}

static void rect(struct chip_state *c, int x, int y, int w, int h, rgba_t col) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) px(c, i, j, col);
}

// 3x5 glyphs, drawn at 2x
static void glyph(struct chip_state *c, int x, int y, const uint8_t rows[5], rgba_t col) {
  for (int r = 0; r < 5; r++)
    for (int b = 0; b < 3; b++)
      if (rows[r] & (4 >> b)) rect(c, x + b * 2, y + r * 2, 2, 2, col);
}
static const uint8_t GLYPH_A[5] = { 2, 5, 7, 5, 5 };
static const uint8_t GLYPH_B[5] = { 6, 5, 6, 5, 6 };

static void draw_board(struct chip_state *c) {
  int W = (int)c->fb_w, H = (int)c->fb_h;

  rect(c, 0, 0, W, H, C_PCB_EDGE);
  rect(c, 1, 1, W - 2, H - 2, C_PCB);

  // pin header holes along the top and bottom edges
  for (int x = 4; x < W - 4; x += 6) {
    rect(c, x, 2, 4, 4, C_GOLD);
    px(c, x + 1, 3, C_BLACK); px(c, x + 2, 3, C_BLACK);
    px(c, x + 1, 4, C_BLACK); px(c, x + 2, 4, C_BLACK);
    rect(c, x, H - 6, 4, 4, C_GOLD);
    px(c, x + 1, H - 5, C_BLACK); px(c, x + 2, H - 5, C_BLACK);
    px(c, x + 1, H - 4, C_BLACK); px(c, x + 2, H - 4, C_BLACK);
  }

  // TB6612FNG (SSOP24) in the middle, legs on the long sides
  int ix = W / 2 - 9, iy = 16;
  for (int i = 0; i < 12; i++) {
    rect(c, ix - 3, iy + 1 + i * 2, 3, 1, C_LEG);
    rect(c, ix + 18, iy + 1 + i * 2, 3, 1, C_LEG);
  }
  rect(c, ix, iy, 18, 25, C_BLACK);
  rect(c, ix + 1, iy + 1, 16, 23, C_IC_TOP);
  rect(c, ix + 2, iy + 2, 2, 2, C_BLACK);            // pin 1 dot

  // decoupling capacitors
  rect(c, ix - 2, iy + 28, 5, 3, C_CAP);
  rect(c, ix + 15, iy + 28, 5, 3, C_CAP);

  // channel labels beside the bars
  glyph(c, 10, BAR_TOP + 9, GLYPH_A, C_WHITE);
  glyph(c, W - 16, BAR_TOP + 9, GLYPH_B, C_WHITE);

  // bar / LED surrounds
  for (int s = 0; s < 2; s++) {
    int x = s == 0 ? 2 : W - 8;
    rect(c, x, BAR_TOP - 1, 6, BAR_H + 2, C_BLACK);
    rect(c, x, BAR_TOP + BAR_H + 3, 6, 6, C_BLACK);
  }

  // STBY LED surround, above the chip
  rect(c, W / 2 - 3, 8, 6, 6, C_BLACK);
  c->stby_drawn = -1;
}

static void draw_stby(struct chip_state *c, bool awake) {
  if (c->stby_drawn == (int8_t)awake) return;
  rect(c, (int)c->fb_w / 2 - 2, 9, 4, 4, awake ? C_FWD : C_LED_OFF);
  c->stby_drawn = (int8_t)awake;
}

static void draw_channel(channel_t *ch, int state, int pct) {
  struct chip_state *c = ch->chip;
  int x = ch->side == 0 ? 3 : (int)c->fb_w - 7;
  rgba_t col = state == ST_FWD     ? C_FWD
             : state == ST_REV     ? C_REV
             : state == ST_BRAKE   ? C_BRAKE
             : state == ST_STANDBY ? C_STANDBY
             :                       C_LED_OFF;
  if (state == ST_BRAKE) pct = 100;
  if (state == ST_STOP || state == ST_STANDBY) pct = 0;
  if (pct > 100) pct = 100;
  int fill = (pct * BAR_H + 50) / 100;

  for (int i = 0; i < BAR_H; i++)                    // bar fills from the bottom
    rect(c, x, BAR_TOP + i, 4, 1, (BAR_H - i) <= fill ? col : C_BAR_BG);
  rect(c, x, BAR_TOP + BAR_H + 4, 4, 4, col);         // LED
}

// ---------------------------------------------------------------------------
// Bridge logic
// ---------------------------------------------------------------------------

static const char *state_name(int s) {
  switch (s) {
    case ST_FWD:     return "forward (CW)";
    case ST_REV:     return "reverse (CCW)";
    case ST_BRAKE:   return "short brake";
    case ST_STANDBY: return "standby (outputs off)";
    default:         return "stop (outputs off)";
  }
}

static void update_outputs(channel_t *ch) {
  chip_state_t *c = ch->chip;
  bool awake = pin_read(c->stby);
  bool in1 = pin_read(ch->in1);
  bool in2 = pin_read(ch->in2);

  int state;
  if (!awake)            state = ST_STANDBY;
  else if (in1 && in2)   state = ST_BRAKE;      // short brake whatever PWM does
  else if (!in1 && !in2) state = ST_STOP;       // high impedance
  else if (ch->duty == 0) state = ST_BRAKE;     // PWM held low -> short brake
  else                   state = in1 ? ST_FWD : ST_REV;

  float drop = attr_read_float(c->drop_attr);
  if (drop < 0) drop = 0;
  float supply = attr_read_float(c->supply_attr) - drop;
  if (supply < 0) supply = 0;

  if (state == ch->last_state && ch->duty == ch->last_duty && supply == ch->last_v)
    return;   // nothing changed

  float v = supply * (float)ch->duty / 100.0f;      // average voltage across the motor
  pin_dac_write(ch->out1, state == ST_FWD ? v : 0.0f);
  pin_dac_write(ch->out2, state == ST_REV ? v : 0.0f);

  if (state != ch->last_state || ch->duty != ch->last_duty) {
    if (state == ST_FWD || state == ST_REV)
      printf("TB6612 %s: %s %d%% (%.2f V)\n", ch->name, state_name(state), ch->duty, v);
    else
      printf("TB6612 %s: %s\n", ch->name, state_name(state));
  }

  draw_channel(ch, state, ch->duty);

  ch->last_state = state;
  ch->last_duty  = ch->duty;
  ch->last_v     = supply;
}

// PWM pin edge: measure high / low times
static void on_pwm_change(void *user_data, pin_t pin, uint32_t value) {
  channel_t *ch = (channel_t *)user_data;
  uint64_t now = get_sim_nanos();

  if (value) {
    if (ch->have_fall) ch->low_ns = now - ch->last_fall;
    ch->last_rise = now;
    ch->have_rise = true;
  } else {
    if (ch->have_rise) ch->high_ns = now - ch->last_rise;
    ch->last_fall = now;
    ch->have_fall = true;
  }
  ch->last_edge = now;

  // need one full high + low period before the duty is valid
  if (ch->high_ns && ch->low_ns) {
    uint64_t total = ch->high_ns + ch->low_ns;
    ch->duty = (int)((ch->high_ns * 100 + total / 2) / total);
    update_outputs(ch);
  }
}

static void on_input_change(void *user_data, pin_t pin, uint32_t value) {
  update_outputs((channel_t *)user_data);
}

static void on_stby_change(void *user_data, pin_t pin, uint32_t value) {
  chip_state_t *c = (chip_state_t *)user_data;
  draw_stby(c, value);
  update_outputs(&c->a);
  update_outputs(&c->b);
}

// PWM has not toggled for a while -> it is a steady level (digitalWrite / wire)
static void check_steady(channel_t *ch, uint64_t now, bool force) {
  if (!force && now - ch->last_edge < PWM_TIMEOUT_NS) {
    update_outputs(ch);   // still PWM - just pick up any supply voltage change
    return;
  }
  ch->duty = pin_read(ch->pwm) ? 100 : 0;
  ch->high_ns = ch->low_ns = 0;
  ch->have_rise = ch->have_fall = false;
  update_outputs(ch);
}

static void on_watchdog(void *user_data) {
  chip_state_t *c = (chip_state_t *)user_data;
  uint64_t now = get_sim_nanos();
  check_steady(&c->a, now, false);
  check_steady(&c->b, now, false);
  draw_stby(c, pin_read(c->stby));
}

// ---------------------------------------------------------------------------

static void channel_init(chip_state_t *c, uint8_t side, channel_t *ch, const char *name,
                         const char *pwm, const char *in1, const char *in2,
                         const char *out1, const char *out2) {
  ch->chip = c;
  ch->side = side;
  ch->name = name;
  ch->pwm  = pin_init(pwm, INPUT_PULLDOWN);
  ch->in1  = pin_init(in1, INPUT_PULLDOWN);
  ch->in2  = pin_init(in2, INPUT_PULLDOWN);
  ch->out1 = pin_init(out1, ANALOG);
  ch->out2 = pin_init(out2, ANALOG);
  ch->last_state = ST_NONE;   // force the first write

  const pin_watch_config_t pwm_watch = {
    .edge = BOTH,
    .pin_change = on_pwm_change,
    .user_data = ch,
  };
  pin_watch(ch->pwm, &pwm_watch);

  const pin_watch_config_t in_watch = {
    .edge = BOTH,
    .pin_change = on_input_change,
    .user_data = ch,
  };
  pin_watch(ch->in1, &in_watch);
  pin_watch(ch->in2, &in_watch);
}

void chip_init(void) {
  printf("*** TB6612FNG chip initialising...\n");
  chip_state_t *c = calloc(1, sizeof(chip_state_t));

  c->vm   = pin_init("VM",  INPUT);
  c->vcc  = pin_init("VCC", INPUT);
  c->gnd  = pin_init("GND", INPUT);
  c->stby = pin_init("STBY", INPUT_PULLDOWN);

  c->supply_attr = attr_init_float("supplyVoltage", DEFAULT_SUPPLY_V);
  c->drop_attr   = attr_init_float("voltageDrop",   DEFAULT_DROP_V);
  printf("TB6612 VM %.1f V, drop %.1f V\n",
         attr_read_float(c->supply_attr), attr_read_float(c->drop_attr));

  c->framebuffer = framebuffer_init(&c->fb_w, &c->fb_h);
  draw_board(c);

  channel_init(c, 0, &c->a, "A", "PWMA", "AIN1", "AIN2", "AO1", "AO2");
  channel_init(c, 1, &c->b, "B", "PWMB", "BIN1", "BIN2", "BO1", "BO2");

  const pin_watch_config_t stby_watch = {
    .edge = BOTH,
    .pin_change = on_stby_change,
    .user_data = c,
  };
  pin_watch(c->stby, &stby_watch);

  check_steady(&c->a, 0, true);
  check_steady(&c->b, 0, true);
  draw_stby(c, pin_read(c->stby));

  const timer_config_t wd_config = {
    .callback = on_watchdog,
    .user_data = c,
  };
  c->watchdog = timer_init(&wd_config);
  timer_start(c->watchdog, WATCHDOG_US, true);
}
