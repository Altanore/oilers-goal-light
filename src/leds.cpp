// LED strip, status LED and the two buttons. Runs 60 times a second in its own task.
#include <driver/rmt_encoder.h>
#include <driver/rmt_tx.h>
#include "app.h"
#include "button.h"

struct Ws2812 {
  rmt_channel_handle_t ch = nullptr;
  rmt_encoder_handle_t enc = nullptr;

  bool begin(int pin, bool dma) {
    rmt_tx_channel_config_t c = {};
    c.gpio_num = (gpio_num_t)pin;
    c.clk_src = RMT_CLK_SRC_DEFAULT;
    c.resolution_hz = 10000000;  // 0.1 us steps
    c.mem_block_symbols = dma ? 1024 : 48;
    c.trans_queue_depth = 2;
    c.flags.with_dma = dma;      // hardware feeds the strip by itself, so Wi-Fi can't cause flicker
    if (rmt_new_tx_channel(&c, &ch) != ESP_OK) { ch = nullptr; return false; }
    rmt_bytes_encoder_config_t e = {};
    e.bit0.level0 = 1; e.bit0.duration0 = 3; e.bit0.level1 = 0; e.bit0.duration1 = 9;
    e.bit1.level0 = 1; e.bit1.duration0 = 9; e.bit1.level1 = 0; e.bit1.duration1 = 3;
    e.flags.msb_first = 1;
    return rmt_new_bytes_encoder(&e, &enc) == ESP_OK && rmt_enable(ch) == ESP_OK;
  }
  void send(const uint8_t *data, size_t len) {
    if (!ch) return;
    rmt_transmit_config_t t = {};
    if (rmt_transmit(ch, enc, data, len, &t) == ESP_OK) rmt_tx_wait_all_done(ch, 50);
  }
};

static Ws2812 strip, statusLed;

void ledsBegin() {
  pinMode(PIN_BTN_FX, INPUT_PULLUP);
  pinMode(PIN_BTN_LAMP, INPUT_PULLUP);
  pinMode(PIN_TXLED, OUTPUT);
  digitalWrite(PIN_TXLED, HIGH);
  if (!strip.begin(PIN_STRIP, true) && !strip.begin(PIN_STRIP, false)) logf("LED strip driver failed to start");
  if (!statusLed.begin(PIN_RGB, false)) logf("Status LED driver failed to start");
}

// ---------------- status LED on the board ("BIOS codes") ----------------
//  red, N blinks then a pause  = error N          blue slow pulse   = waiting for Wi-Fi setup
//  orange slow pulse           = tracking a game  green short blink = all good
//  purple fast blink           = installing an update          white = starting up
static void statusFrame(uint32_t ms) {
  bool upd, setup, live, okLight, starting;
  int code = 0;
  {
    Lock l;
    upd = app.updating;
    setup = app.net == NetState::Setup && app.firstSetup;
    live = app.activeGame != 0;
    okLight = app.cfg.okLight;
    starting = app.net == NetState::Starting || (app.net == NetState::Connecting && !app.err[ERR_WIFI]);
    for (int i = 1; i < ERR_COUNT && !code; i++) if (app.err[i]) code = i;
  }
  Rgb c;
  bool blink = false;
  const float pulse = 0.5f - 0.5f * cosf(ms / 3000.0f * 2 * (float)M_PI);
  if (upd) {
    blink = ms % 300 < 150;
    if (blink) c = {0.6f, 0, 1};
  } else if (setup) {
    c = mul({0, 0, 1}, pulse);
  } else if (code) {
    const uint32_t t = ms % (code * 500 + 2000);
    blink = t < (uint32_t)code * 500 && t % 500 < 250;
    if (blink) c = {1, 0, 0};
  } else if (starting) {
    c = {0.5f, 0.5f, 0.5f};
  } else if (live) {
    c = mul({1, 0.3f, 0}, pulse);
  } else if (okLight && ms % 5000 < 120) {
    c = {0, 0.6f, 0};
  }
  uint8_t px[3] = {(uint8_t)(c.g * 40), (uint8_t)(c.r * 40), (uint8_t)(c.b * 40)};
  static uint8_t old[3] = {1, 1, 1};
  static uint32_t sentAt = 0;
  if (memcmp(px, old, 3) || ms - sentAt > 1000) { statusLed.send(px, 3); memcpy(old, px, 3); sentAt = ms; }
  digitalWrite(PIN_TXLED, (blink && code && !upd) ? LOW : HIGH);  // same red count on the plain LED
}

// ---------------- strip ----------------
static void stripFrame(uint32_t now) {
  static Rgb px[LED_COUNT], base[LED_COUNT];
  static uint8_t out[LED_COUNT * 3];
  static uint32_t baseSince = 0;
  static bool wasShow = false;
  float brightness;
  {
    Lock l;
    const Settings &s = app.cfg;
    // finished shows: goal -> (win) -> back to normal
    if (app.show != Show::None && now - app.showAt >= app.showLen) {
      const bool goal = app.show == Show::Goal;
      app.show = Show::None;
      if (goal && app.winPending) startShow(Show::Win, s.winSecs * 1000UL);
      app.winPending = false;
    }
    Show show = app.show;
    uint32_t t = now - app.showAt;
    if (show == Show::None && app.shootout && !app.shootoutHidden) { show = Show::Shootout; t = now; }

    if (app.holdMs >= Button::CANCEL_MS) {  // Wi-Fi reset countdown: ring fills up with white
      renderFill((app.holdMs - Button::CANCEL_MS) / (float)(Button::LONG_MS - Button::CANCEL_MS), C_WHITE, px, LED_COUNT);
      brightness = 0.6f;
      wasShow = true;
    } else if (app.holdMs >= Button::HOLD_MS) {  // "let go now" to switch goal effects
      renderFill(1, s.goalFx ? mul(C_BLUE, 0.3f) : C_ORANGE, px, LED_COUNT);
      brightness = 0.6f;
      wasShow = true;
    } else if (show != Show::None) {
      switch (show) {
        case Show::Goal: renderGoal(t, px, LED_COUNT); break;
        case Show::Win: renderWin(t, app.showSeed, px, LED_COUNT); break;
        case Show::Shootout: renderShootout(t, px, LED_COUNT); break;
        case Show::FxOn: renderFill(clamp01(t / 900.0f), C_ORANGE, px, LED_COUNT); break;
        default: renderFill(1 - clamp01(t / 900.0f), C_BLUE, px, LED_COUNT); break;
      }
      brightness = s.goalBright / 100.0f;
      wasShow = true;
    } else {
      if (wasShow) { baseSince = now; wasShow = false; }
      const Look k0 = app.ring.shown(s.look, s.gameLook);
      static uint8_t lastMode = MODE_OFF;
      if (lastMode == MODE_OFF && k0.mode != MODE_OFF) baseSince = now;  // fade in when switched on
      lastMode = k0.mode;
      if (app.firstSetup && app.net == NetState::Setup) renderSetup(now, base, LED_COUNT);
      else if (k0.mode == MODE_SOLID) renderSolid(k0.solid, base, LED_COUNT);
      else if (k0.mode == MODE_ANIM) renderAnim(k0.anim, now, base, LED_COUNT);
      else for (auto &c : base) c = k0.mode == MODE_WARM ? C_WARM : Rgb();
      const float k = clamp01((now - baseSince) / 1200.0f);  // ease back in after a show
      for (int i = 0; i < LED_COUNT; i++) px[i] = mul(base[i], k);
      brightness = s.bright / 100.0f;
    }
  }
  packGrb(px, LED_COUNT, brightness, MAX_MILLIAMPS, out);
  strip.send(out, sizeof out);
}

// ---------------- buttons ----------------
static void buttons(uint32_t now) {
  static Button fx, lamp;
  const Button::Event e = fx.update(digitalRead(PIN_BTN_FX) == LOW, now);
  const Button::Event le = lamp.update(digitalRead(PIN_BTN_LAMP) == LOW, now);
  Lock l;
  app.holdMs = fx.heldMs;
  Settings &s = app.cfg;
  switch (e) {
    case Button::Click1:
      if (app.show != Show::None || (app.shootout && !app.shootoutHidden)) { stopShow(); break; }
      app.ring.next(s.look, s.gameLook, s.stripMode != LAMP_MANUAL);
      saveSoon();
      break;
    case Button::Click2:
      app.ring.variant(s.look, s.gameLook);
      saveSoon();
      break;
    case Button::Click3:
      logf("Demo goal (button)");
      startShow(Show::Goal);
      break;
    case Button::HoldRelease:
      s.goalFx = !s.goalFx;
      logf("Goal effects switched %s (button)", s.goalFx ? "on" : "off");
      startShow(s.goalFx ? Show::FxOn : Show::FxOff);
      saveSoon();
      break;
    case Button::LongHold:
      logf("Wi-Fi reset (button)");
      app.forgetWifi = true;
      break;
    default: break;
  }
  if (le == Button::Click1 || le == Button::Click3) setLamp(!app.lampOn);
}

void ledsTask(void *) {
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    const uint32_t now = millis();
    buttons(now);
    stripFrame(now);
    statusFrame(now);
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(16));
  }
}
