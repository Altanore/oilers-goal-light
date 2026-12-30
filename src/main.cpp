// Oilers goal light
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <stdarg.h>
#include "app.h"

App app;
SemaphoreHandle_t appLock;
volatile uint32_t netBeat = 0;
LogLine logBuf[LOG_LINES];
uint32_t logCount = 0;
static Preferences prefs;

// A new version must prove it works before it is kept; otherwise the old one comes back by itself.
extern "C" bool verifyRollbackLater() { return true; }

void logf(const char *fmt, ...) {
  char line[sizeof(LogLine::text)];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  Lock l;
  LogLine &e = logBuf[logCount++ % LOG_LINES];
  e.at = clockOk() ? time(nullptr) : 0;
  strlcpy(e.text, line, sizeof e.text);
  Serial.println(line);
}

bool clockOk() { return time(nullptr) > 1750000000; }

int minutesNow() {
  time_t t = time(nullptr);
  struct tm tm;
  localtime_r(&t, &tm);
  return tm.tm_hour * 60 + tm.tm_min;
}

void setErr(Err e, bool on) {
  static const char *names[] = {"", "No Wi-Fi", "No internet", "NHL scores not answering", "NHL scores unreadable", "Clock not set", "Update failed"};
  Lock l;
  if (app.err[e] == on) return;
  app.err[e] = on;
  app.errSince[e] = on ? time(nullptr) : 0;
  logf("%s: %s", on ? "Problem" : "Fixed", names[e]);
}

void saveSoon() {
  Lock l;
  app.cfgDirty = true;
  app.cfgDirtyAt = millis();
}

void setLamp(bool on) {
  Lock l;
  if (app.lampOn == on) return;
  app.lampOn = on;
  digitalWrite(PIN_RELAY, on ? HIGH : LOW);
  app.lampDirty = true;
  saveSoon();
}

void startShow(Show s, uint32_t len) {
  Lock l;
  if (!len) len = s == Show::Goal ? GOAL_MS : s == Show::Shootout ? 15000 : s == Show::Win ? app.cfg.winSecs * 1000UL : 1100;
  app.show = s;
  app.showAt = millis();
  app.showLen = len;
  app.showSeed = esp_random();
}

void stopShow() {
  Lock l;
  app.show = Show::None;
  app.winPending = false;
  if (app.shootout) app.shootoutHidden = true;
}

static void loadSettings() {
  prefs.begin("lamp");
  Settings &s = app.cfg;
  // Shorter data (from an older version) fills the first part and the rest keeps its defaults.
  // Longer data (from a newer version) is simply cut off.
  static uint8_t raw[1024];
  const size_t len = prefs.getBytesLength("cfg1");
  if (len >= offsetof(Settings, goalDelay) && len <= sizeof raw && prefs.getBytes("cfg1", raw, sizeof raw) == len) memcpy(&s, raw, min(len, sizeof s));
  s.name[sizeof s.name - 1] = 0;
  memset(s.spare, 0, sizeof s.spare);
  hostFromName(s.name, app.host);
  s.tz[sizeof s.tz - 1] = s.tzName[sizeof s.tzName - 1] = 0;
  for (Look *l : {&s.look, &s.gameLook})
    if (l->mode >= MODE_COUNT || l->solid >= SOLID_COUNT || l->anim >= ANIM_COUNT) *l = Look();
  if (s.goalDelay > 60) s.goalDelay = 0;
  if (s.stripMode > LAMP_GAMEDAYS) s.stripMode = LAMP_MANUAL;
  const uint8_t ring = prefs.getUChar("ring", 1);
  if (s.stripMode != LAMP_MANUAL) { app.ring.lit = ring & 1; app.ring.gameLook = ring & 2; app.ring.cycledOff = ring & 4; }
  app.lampOn = prefs.getBool("lamp", false);
}

static void persist() {
  Settings copy;
  uint8_t ring;
  bool lamp, saveLamp;
  {
    Lock l;
    if (!app.cfgDirty || millis() - app.cfgDirtyAt < 3000) return;  // wait for the fiddling to stop, saves flash wear
    app.cfgDirty = false;
    copy = app.cfg;
    ring = app.ring.lit | app.ring.gameLook << 1 | app.ring.cycledOff << 2;
    lamp = app.lampOn;
    saveLamp = app.lampDirty;
    app.lampDirty = false;
  }
  prefs.putBytes("cfg1", &copy, sizeof copy);
  prefs.putUChar("ring", ring);
  if (saveLamp) prefs.putBool("lamp", lamp);
}

// A timer only acts when its own answer changes, so the buttons always win until the next on/off time.
// The last answer is saved, so a power cut doesn't undo what someone chose by hand.
struct Timer {
  const char *wantKey, *setKey;
  bool loaded = false;
  int8_t before = -1;
  uint32_t key = 0;

  // Returns true when something should be switched; "want" says which way.
  bool step(uint8_t mode, uint16_t on, uint16_t off, bool today, bool yesterday, bool &want) {
    if (mode == LAMP_MANUAL) {
      if (key || !loaded) prefs.putUInt(setKey, 0);
      loaded = true;
      before = -1;
      key = 0;
      return false;
    }
    const uint32_t k = mode | (uint32_t)on << 4 | (uint32_t)off << 16;
    if (!loaded) {
      loaded = true;
      if (prefs.getUInt(setKey, 0) == k) { key = k; before = prefs.getBool(wantKey, false); }
    }
    want = lampShouldBeOn(mode, minutesNow(), on, off, today, yesterday);
    if (before == (int8_t)want && key == k) return false;
    before = want;
    key = k;
    prefs.putBool(wantKey, want);
    prefs.putUInt(setKey, k);
    return true;
  }
};

static void timers() {
  static Timer lamp{"twant", "tkey"}, ring{"rwant", "rkey"};
  Settings s;
  bool today, yesterday, ready;
  { Lock l; s = app.cfg; today = app.gameToday; yesterday = app.gameYesterday; ready = app.schedLoaded; }
  const bool clock = clockOk();
  auto usable = [&](uint8_t mode) { return mode == LAMP_MANUAL || (clock && (mode != LAMP_GAMEDAYS || ready)); };
  bool want = false;
  if (usable(s.lampMode) && lamp.step(s.lampMode, s.lampOn, s.lampOff, today, yesterday, want)) {
    setLamp(want);
    logf("Lamp timer: %s", want ? "on" : "off");
  }
  if (usable(s.stripMode) && ring.step(s.stripMode, s.stripOn, s.stripOff, today, yesterday, want)) {
    Lock l;
    app.ring.timerEdge(want, s.stripMode == LAMP_GAMEDAYS);
    saveSoon();
    logf("Light ring timer: %s", want ? "on" : "off");
  }
}

static void confirmUpdate() {
  static bool done = false;
  if (done) return;
  bool online;
  { Lock l; online = app.net == NetState::Online; }
  if (!(online && millis() > 60000) && millis() < 300000) return;
  done = true;
  Preferences p;
  if (p.begin("wifi")) { if (p.isKey("trying")) p.remove("trying"); p.end(); }
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    logf("Version " FW_VERSION " is working, keeping it");
  }
}

void setup() {
  pinMode(PIN_RELAY, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);
  appLock = xSemaphoreCreateRecursiveMutex();
  Serial.begin(115200);
  #if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // never wait for a computer that is not listening
#endif
  loadSettings();
  digitalWrite(PIN_RELAY, app.lampOn ? HIGH : LOW);
  setenv("TZ", app.cfg.tz, 1);
  tzset();
  logf("Oilers goal light " FW_VERSION " started (reason %d, %u KB PSRAM)", (int)esp_reset_reason(), (unsigned)(ESP.getPsramSize() / 1024));
  ledsBegin();
  xTaskCreatePinnedToCore(ledsTask, "leds", 6144, nullptr, 5, nullptr, 1);
  webBegin();
  netBeat = millis();
  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
}

void loop() {
  webLoop();
  revealScores();
  static uint32_t tick = 0;
  if (millis() - tick > 500) {
    tick = millis();
    persist();
    timers();
    confirmUpdate();
    bool restart;
    { Lock l; restart = app.restart; if (restart) app.cfgDirtyAt = millis() - 5000; }
    if (restart) { persist(); delay(800); ESP.restart(); }
    if (millis() - netBeat > 10 * 60000UL) { logf("Network task stuck, restarting"); delay(100); ESP.restart(); }
  }
  delay(2);
}
