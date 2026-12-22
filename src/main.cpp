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
  Settings loaded;
  // Stored with a size check: if a future version changes the layout, defaults are used instead of garbage.
  if (prefs.getBytesLength("cfg1") == sizeof(Settings) && prefs.getBytes("cfg1", &loaded, sizeof loaded) == sizeof loaded) s = loaded;
  s.tz[sizeof s.tz - 1] = s.tzName[sizeof s.tzName - 1] = 0;
  if (s.mode >= MODE_COUNT) s.mode = MODE_ANIM;
  app.lampOn = prefs.getBool("lamp", false);
}

static void persist() {
  Settings copy;
  bool lamp, saveLamp;
  {
    Lock l;
    if (!app.cfgDirty || millis() - app.cfgDirtyAt < 3000) return;  // wait for the fiddling to stop, saves flash wear
    app.cfgDirty = false;
    copy = app.cfg;
    lamp = app.lampOn;
    saveLamp = app.lampDirty;
    app.lampDirty = false;
  }
  prefs.putBytes("cfg1", &copy, sizeof copy);
  if (saveLamp) prefs.putBool("lamp", lamp);
}

// The timer only acts when its own answer changes, so the button always wins until the next on/off time.
static void lampTimer() {
  static int8_t before = -1;
  static uint32_t key = 0;
  bool want;
  uint32_t k;
  {
    Lock l;
    const Settings &s = app.cfg;
    if (s.lampMode == LAMP_MANUAL) { before = -1; key = 0; return; }
    if (!clockOk() || (s.lampMode == LAMP_GAMEDAYS && !app.schedLoaded)) return;
    k = s.lampMode | (uint32_t)s.lampOn << 4 | (uint32_t)s.lampOff << 16;
    want = lampShouldBeOn(s.lampMode, minutesNow(), s.lampOn, s.lampOff, app.gameToday, app.gameYesterday);
  }
  if (before < 0 && key == 0 && prefs.getUInt("tkey", 0) == k) before = prefs.getBool("twant", false);  // same as before the power cut
  if (before != (int8_t)want || key != k) {
    const bool act = before != (int8_t)want || (key != 0 && key != k);
    before = want;
    key = k;
    prefs.putBool("twant", want);
    prefs.putUInt("tkey", k);
    if (act) { setLamp(want); logf("Lamp timer: %s", want ? "on" : "off"); }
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
  static uint32_t tick = 0;
  if (millis() - tick > 500) {
    tick = millis();
    persist();
    lampTimer();
    confirmUpdate();
    bool restart;
    { Lock l; restart = app.restart; if (restart) app.cfgDirtyAt = millis() - 5000; }
    if (restart) { persist(); delay(800); ESP.restart(); }
    if (millis() - netBeat > 10 * 60000UL) { logf("Network task stuck, restarting"); delay(100); ESP.restart(); }
  }
  delay(2);
}
