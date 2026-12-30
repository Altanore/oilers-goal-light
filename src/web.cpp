// The settings page and its little API.
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include "app.h"

extern const char pageStart[] asm("_binary_web_index_html_start");

static WebServer server(80);
static DNSServer dns;
static bool dnsOn = false;

static const char *errTitle[] = {"",
  "No Wi-Fi", "Wi-Fi works, but no internet", "NHL scores aren't answering",
  "NHL scores have changed format", "The clock isn't set", "An update didn't install"};
static const char *errHelp[] = {"",
  "The lamp can't reach your Wi-Fi. Check that the router is on. If you changed the Wi-Fi name or password, join the \"" SETUP_AP "\" network with your phone to update it.",
  "Try restarting your router. The lamp keeps checking and recovers by itself.",
  "This is usually a short outage at the NHL's end. The lamp keeps trying and recovers by itself.",
  "The lamp needs a newer version to understand the scores. Check for updates below.",
  "The lamp needs the internet to know the time. It keeps trying by itself.",
  "The lamp is still running the previous version. You can try again below."};

// Changes are only accepted from the lamp's own page, not from other websites open in the same browser.
static bool allowed() {
  if (server.header("X-Lamp") == "1") return true;
  server.send(403, "text/plain", "Not allowed");
  return false;
}

static void sendState() {
  JsonDocument d;
  {
    Lock l;
    const Settings &s = app.cfg;
    d["fw"] = FW_VERSION;
    d["now"] = clockOk() ? (int64_t)time(nullptr) : 0;
    d["minutes"] = clockOk() ? minutesNow() : -1;
    d["uptime"] = millis() / 1000;
    d["setup"] = app.net == NetState::Setup;
    d["name"] = s.name;
    d["host"] = app.host;
    d["ap"] = app.apName;
    JsonArray pe = d["peers"].to<JsonArray>();
    for (const Peer &p : app.peers) if (p.id) {
      JsonObject o = pe.add<JsonObject>();
      o["name"] = p.name; o["host"] = p.host; o["ip"] = p.ip;
    }
    d["lamp"] = app.lampOn;
    d["show"] = (int)app.show;
    JsonObject w = d["wifi"].to<JsonObject>();
    w["ssid"] = app.ssid;
    w["ip"] = app.ip;
    w["rssi"] = app.rssi;
    w["online"] = app.net == NetState::Online;
    w["result"] = app.wifiResult;

    JsonObject g = d["game"].to<JsonObject>();
    g["active"] = app.activeGame;
    g["schedule"] = app.schedLoaded;
    if (app.activeGame) {
      static const char *ph[] = {"wait", "pre", "live", "over"};
      g["phase"] = ph[(int)app.score.phase];
      g["us"] = app.score.us;
      g["them"] = app.score.them;
      g["period"] = app.score.period;
      g["so"] = app.score.shootout;
      g["int"] = app.score.intermission;
      g["age"] = app.lastScoreAt ? (int64_t)(time(nullptr) - app.lastScoreAt) : -1;
    }
    JsonArray next = d["next"].to<JsonArray>();
    const time_t now = time(nullptr);
    for (int i = 0; i < app.gameCount && next.size() < 5; i++) {
      const Game &x = app.games[i];
      if (x.done || x.start + 4 * 3600 < now) continue;
      JsonObject o = next.add<JsonObject>();
      o["id"] = x.id;
      o["opp"] = x.opp;
      o["home"] = x.home;
      o["start"] = x.start;
      o["off"] = x.off;
      bool sk = false;
      for (uint32_t k : s.skip) sk |= k == x.id;
      o["skip"] = sk;
    }

    JsonObject c = d["cfg"].to<JsonObject>();
    c["goalFx"] = s.goalFx; c["shootoutFx"] = s.shootoutFx;
    const Look k = app.ring.shown(s.look, s.gameLook);
    c["mode"] = k.mode; c["solid"] = k.solid; c["anim"] = k.anim;
    d["gameLookOn"] = app.ring.lit && app.ring.gameLook;
    c["stripMode"] = s.stripMode; c["stripOn"] = s.stripOn; c["stripOff"] = s.stripOff;
    c["gdMode"] = s.gameLook.mode; c["gdSolid"] = s.gameLook.solid; c["gdAnim"] = s.gameLook.anim;
    c["goalDelay"] = s.goalDelay;
    c["bright"] = s.bright; c["goalBright"] = s.goalBright; c["winSecs"] = s.winSecs;
    c["lampMode"] = s.lampMode; c["lampOn"] = s.lampOn; c["lampOff"] = s.lampOff;
    c["quiet"] = s.quiet; c["quietFrom"] = s.quietFrom; c["quietTo"] = s.quietTo;
    c["autoUpdate"] = s.autoUpdate; c["okLight"] = s.okLight;
    c["tz"] = s.tz; c["tzName"] = s.tzName;

    JsonArray e = d["errors"].to<JsonArray>();
    for (int i = 1; i < ERR_COUNT; i++) if (app.err[i]) {
      JsonObject o = e.add<JsonObject>();
      o["code"] = i; o["title"] = errTitle[i]; o["help"] = errHelp[i]; o["since"] = (int64_t)app.errSince[i];
    }
    JsonObject u = d["update"].to<JsonObject>();
    u["version"] = app.updateVersion; u["status"] = app.updateStatus; u["busy"] = app.updating; u["progress"] = app.updateProgress;
  }
  String out;
  serializeJson(d, out);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", out);
}

static void sendLog() {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  {
    Lock l;
    const uint32_t n = min(logCount, (uint32_t)LOG_LINES);
    for (uint32_t i = 0; i < n; i++) {
      const LogLine &x = logBuf[(logCount - 1 - i) % LOG_LINES];
      JsonObject o = a.add<JsonObject>();
      o["at"] = (int64_t)x.at;
      o["text"] = (const char *)x.text;
    }
  }
  String out;
  serializeJson(d, out);
  server.send(200, "application/json", out);
}

static void applySettings() {
  if (!allowed()) return;
  JsonDocument d;
  if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "Bad request"); return; }
  {
    Lock l;
    Settings &s = app.cfg;
    auto num = [&](const char *k, auto &v, int lo, int hi) { if (d[k].is<int>()) v = constrain(d[k].as<int>(), lo, hi); };
    auto flag = [&](const char *k, bool &v) { if (d[k].is<bool>()) v = d[k]; };
    flag("goalFx", s.goalFx); flag("shootoutFx", s.shootoutFx); flag("quiet", s.quiet);
    flag("autoUpdate", s.autoUpdate); flag("okLight", s.okLight);
    if (d["mode"].is<int>() || d["solid"].is<int>() || d["anim"].is<int>()) {
      int m = -1, so = -1, an = -1;
      num("mode", m, 0, MODE_COUNT - 1); num("solid", so, 0, SOLID_COUNT - 1); num("anim", an, 0, ANIM_COUNT - 1);
      app.ring.pick(s.look, s.gameLook, s.stripMode != LAMP_MANUAL, m, so, an);
    }
    const bool wasTimer = s.stripMode != LAMP_MANUAL;
    num("stripMode", s.stripMode, 0, 2); num("stripOn", s.stripOn, 0, 1439); num("stripOff", s.stripOff, 0, 1439);
    app.ring.timerModeChanged(s.look, wasTimer, s.stripMode != LAMP_MANUAL);
    num("gdMode", s.gameLook.mode, 0, MODE_WARM); num("gdSolid", s.gameLook.solid, 0, SOLID_COUNT - 1); num("gdAnim", s.gameLook.anim, 0, ANIM_COUNT - 1);
    num("goalDelay", s.goalDelay, 0, 60);
    num("bright", s.bright, 5, 100); num("goalBright", s.goalBright, 5, 100); num("winSecs", s.winSecs, 10, 600);
    num("lampMode", s.lampMode, 0, 2); num("lampOn", s.lampOn, 0, 1439); num("lampOff", s.lampOff, 0, 1439);
    num("quietFrom", s.quietFrom, 0, 1439); num("quietTo", s.quietTo, 0, 1439);
    if (d["tz"].is<const char *>() && strlen(d["tz"]) >= 4 && strlen(d["tz"]) < sizeof s.tz) {
      strlcpy(s.tz, d["tz"], sizeof s.tz);
      strlcpy(s.tzName, d["tzName"] | "Custom", sizeof s.tzName);
      setenv("TZ", s.tz, 1);
      tzset();
    }
    if (d["name"].is<const char *>()) {
      char tidy[NAME_MAX_BYTES + 1];
      cleanName(d["name"], tidy);
      if (strcmp(tidy, s.name)) {
        strlcpy(s.name, tidy, sizeof s.name);
        hostFromName(s.name, app.host);
        logf("Lamp name: %s, address http://%s.local", *s.name ? s.name : "(none)", app.host);
        if (app.net == NetState::Online && !app.apOn) app.restart = true;  // so the router learns the new name too
      }
    }
    if (d["skipId"].is<uint32_t>()) {
      const uint32_t id = d["skipId"];
      const bool on = d["skip"] | false;
      for (auto &k : s.skip) if (k == id) k = 0;
      if (on) {
        memmove(&s.skip[1], &s.skip[0], sizeof s.skip - sizeof s.skip[0]);  // newest first, oldest falls off
        s.skip[0] = id;
      }
    }
    if (d["lamp"].is<bool>()) setLamp(d["lamp"]);
    saveSoon();
  }
  sendState();
}

static void doAction() {
  if (!allowed()) return;
  const String a = server.arg("plain");
  {
    Lock l;
    if (a == "goal") startShow(Show::Goal);
    else if (a == "win") startShow(Show::Win, 24000);
    else if (a == "shootout") startShow(Show::Shootout);
    else if (a == "stop") stopShow();
    else if (a == "check") { app.updateCheck = true; strlcpy(app.updateStatus, "Checking...", sizeof app.updateStatus); }
    else if (a == "install") { app.updateInstall = true; strlcpy(app.updateStatus, "Starting...", sizeof app.updateStatus); }
    else if (a == "restart") app.restart = true;
    else if (a == "forget") app.forgetWifi = true;
    else { server.send(400, "text/plain", "Unknown"); return; }
  }
  sendState();
}

static void scan() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_FAILED) { WiFi.scanNetworks(true); n = WIFI_SCAN_RUNNING; }
  if (n < 0) { server.send(200, "application/json", "{\"busy\":true}"); return; }
  JsonDocument d;
  JsonArray a = d["list"].to<JsonArray>();
  for (int i = 0; i < n; i++) {  // strongest first, no duplicates
    const String s = WiFi.SSID(i);
    bool dup = s.isEmpty();
    for (JsonObject o : a) dup |= s == o["ssid"].as<const char *>();
    if (dup) continue;
    JsonObject o = a.add<JsonObject>();
    o["ssid"] = s;
    o["rssi"] = WiFi.RSSI(i);
    o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  String out;
  serializeJson(d, out);
  server.send(200, "application/json", out);
}

static void setWifi() {
  if (!allowed()) return;
  JsonDocument d;
  const bool bad = deserializeJson(d, server.arg("plain")) != DeserializationError::Ok;
  const char *ssid = d["ssid"] | "", *pass = d["pass"] | "";
  if (bad || !*ssid || strlen(ssid) > 32 || strlen(pass) > 64) { server.send(400, "text/plain", "Bad request"); return; }
  {
    Lock l;
    strlcpy(app.newSsid, ssid, sizeof app.newSsid);
    strlcpy(app.newPass, pass, sizeof app.newPass);
    app.wifiResult = 1;
    app.wifiRequest = true;
  }
  server.send(200, "application/json", "{}");
}

// Manual update: a firmware.bin chosen on the page
static bool upOk = false;
static String upErr;
static void uploadChunk() {
  HTTPUpload &u = server.upload();
  if (u.status == UPLOAD_FILE_START) {
    upErr = "";
    upOk = server.header("X-Lamp") == "1";
    if (!upOk) return;
    { Lock l; if (app.updating) upOk = false; else app.updating = true; }
    if (!upOk) { upErr = "Another update is already running"; return; }
    logf("Update from file: %s", u.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) { upErr = Update.errorString(); upOk = false; }
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (upOk && Update.write(u.buf, u.currentSize) != u.currentSize) { upErr = Update.errorString(); upOk = false; Update.abort(); }
  } else if (u.status == UPLOAD_FILE_END) {
    if (upOk && !Update.end(true)) { upErr = Update.errorString(); upOk = false; }
    if (upErr != "Another update is already running") { Lock l; app.updating = false; }
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    if (upOk) Update.abort();
    upOk = false;
    Lock l;
    app.updating = false;
  }
}
static void uploadDone() {
  if (!allowed()) return;
  if (upOk) {
    upOk = false;
    server.send(200, "text/plain", "ok");
    logf("Update from file installed, restarting");
    Lock l;
    app.restart = true;
  } else {
    server.send(400, "text/plain", upErr.length() ? upErr : String("That file isn't a lamp update"));
  }
}

void webBegin() {
  static const char *hdrs[] = {"X-Lamp"};
  server.collectHeaders(hdrs, 1);
  server.on("/", HTTP_GET, [] {
    server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html; charset=utf-8", pageStart);
  });
  server.on("/api/state", HTTP_GET, sendState);
  server.on("/api/log", HTTP_GET, sendLog);
  server.on("/api/scan", HTTP_GET, scan);
  server.on("/api/set", HTTP_POST, applySettings);
  server.on("/api/do", HTTP_POST, doAction);
  server.on("/api/wifi", HTTP_POST, setWifi);
  server.on("/api/upload", HTTP_POST, uploadDone, uploadChunk);
  server.onNotFound([] {
    bool ap;
    { Lock l; ap = app.apOn; }
    if (ap) {  // makes phones pop up the setup page by themselves
      server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
      server.send(302, "text/plain", "");
    } else {
      server.send(404, "text/plain", "Not found");
    }
  });
}

void webLoop() {
  static bool started = false;
  bool ap, any;
  { Lock l; ap = app.apOn; any = ap || app.net == NetState::Online; }
  if (!started) {
    if (!any) return;
    server.begin();
    started = true;
  }
  if (ap != dnsOn) {
    dnsOn = ap;
    if (ap) dns.start(53, "*", WiFi.softAPIP());
    else dns.stop();
  }
  if (dnsOn) dns.processNextRequest();
  server.handleClient();
}
