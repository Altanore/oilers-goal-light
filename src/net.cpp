// Wi-Fi, clock, NHL scores and firmware updates. Runs in its own task so slow
// internet never freezes the lights or the buttons.
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_mac.h>
#include <esp_sntp.h>
#include <mbedtls/sha256.h>
#include "app.h"

extern const uint8_t caBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t caBundleEnd[] asm("_binary_x509_crt_bundle_end");

static Preferences wifiPrefs;
static GameTracker tracker;
static char savedSsid[33], savedPass[65];

// ---------------- download into (PS)RAM ----------------
class MemSink : public Stream {
 public:
  char *buf = nullptr;
  size_t len = 0, cap = 0, limit;
  explicit MemSink(size_t lim) : limit(lim) {}
  ~MemSink() { free(buf); }
  size_t write(const uint8_t *d, size_t n) override {
    netBeat = millis();
    if (len + n + 1 > cap) {
      size_t want = max(cap * 2, len + n + 1);
      want = max(want, (size_t)16384);
      if (len + n + 1 > limit) return 0;
      char *p = (char *)realloc(buf, min(want, limit));
      if (!p) return 0;
      buf = p;
      cap = min(want, limit);
    }
    memcpy(buf + len, d, n);
    len += n;
    buf[len] = 0;
    return n;
  }
  size_t write(uint8_t b) override { return write(&b, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
};

static NetworkClientSecure tls;
static HTTPClient http;
static String httpHost;

// Returns the HTTP code, or a negative number if no connection could be made.
static int fetch(const String &url, MemSink &out) {
  const String host = url.substring(0, url.indexOf('/', 8));
  if (host != httpHost) { http.end(); tls.stop(); httpHost = host; }
  tls.setCACertBundle(caBundleStart, caBundleEnd - caBundleStart);
  http.setReuse(true);  // keeps the secure connection open between score checks
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("OilersGoalLight/" FW_VERSION);
  if (!http.begin(tls, url)) return -100;
  int code = http.GET();
  if (code == 200 && http.writeToStream(&out) < 0) code = -101;
  http.end();
  // Only live score checks reuse the connection (other addresses may redirect to a different server)
  if (code != 200 || url.indexOf("/gamecenter/") < 0) { tls.stop(); httpHost = ""; }
  netBeat = millis();
  return code;
}

static bool internetWorks() {
  NetworkClient c;
  const bool ok = c.connect(IPAddress(1, 1, 1, 1), 443, 4000) || c.connect(IPAddress(8, 8, 8, 8), 443, 4000);
  c.stop();
  return ok;
}

// ---------------- error bookkeeping for the score feed ----------------
static int nhlFails = 0;
static void nhlOk() {
  nhlFails = 0;
  setErr(ERR_INTERNET, false);
  setErr(ERR_NHL_DOWN, false);
  setErr(ERR_NHL_FORMAT, false);
}
static void nhlFailed(int code, bool badFormat) {
  nhlFails++;
  if (nhlFails == 1) logf(badFormat ? "Score data could not be read (%d)" : "Score check failed (%d)", code);
  if (nhlFails < 3) return;  // one-off hiccups are normal
  if (badFormat) {
    setErr(ERR_NHL_FORMAT, true);
    setErr(ERR_NHL_DOWN, false);
    setErr(ERR_INTERNET, false);
  } else {
    const bool net = internetWorks();
    setErr(ERR_INTERNET, !net);
    setErr(ERR_NHL_DOWN, net);
  }
}

// ---------------- schedule ----------------
static bool loadSchedule(const char *path) {
  MemSink body(700 * 1024);
  const int code = fetch(String(NHL_API) + path, body);
  if (code != 200) { nhlFailed(code, false); return false; }
  static Game list[MAX_GAMES];
  const int n = parseSchedule(body.buf, body.len, TEAM, list, MAX_GAMES);
  if (n < 0) { nhlFailed(body.len, true); return false; }
  nhlOk();
  Lock l;
  memcpy(app.games, list, sizeof(Game) * n);
  app.gameCount = n;
  if (!app.schedLoaded) logf("Schedule loaded: %d games", n);
  app.schedLoaded = true;
  app.schedAt = time(nullptr);
  return true;
}

static bool isSkipped(uint32_t id) {
  for (uint32_t s : app.cfg.skip) if (s && s == id) return true;
  return false;
}

static long dayNumber(time_t t) {
  struct tm tm;
  localtime_r(&t, &tm);
  return (tm.tm_year * 366L) + tm.tm_yday;
}

static void updateGameDays() {
  const time_t now = time(nullptr);
  const long today = dayNumber(now), yesterday = dayNumber(now - 86400);
  Lock l;
  bool a = false, b = false;
  for (int i = 0; i < app.gameCount; i++) {
    if (app.games[i].off || llabs(app.games[i].start - now) > 3 * 86400) continue;
    const long d = dayNumber(app.games[i].start);
    a |= d == today;
    b |= d == yesterday;
  }
  app.gameToday = a;
  app.gameYesterday = b;
}

// ---------------- live score ----------------
static bool quietNow() {
  return app.cfg.quiet && inWindow(minutesNow(), app.cfg.quietFrom, app.cfg.quietTo);
}

static RevealQueue pending;  // guarded by Lock

static void applySample(uint32_t id, const Sample &s) {
  Reveal r;
  r.s = s;
  r.ev = tracker.onSample(id, s, millis());
  r.shootout = tracker.inShootout(millis());
  Lock l;
  r.at = millis();
  pending.push(r);
}

// Called all the time from the main loop, so a slow download can't make a goal late.
void revealScores() {
  Lock l;
  if (app.shootout && time(nullptr) - app.lastScoreAt > 180 && pending.empty()) app.shootout = false;  // lost contact
  Reveal r;
  while (pending.pop(millis(), app.cfg.goalDelay * 1000UL, r)) {
    static bool so = false;
    const Sample &s = r.s;
    app.score = s;
    app.lastScoreAt = time(nullptr);
    const bool show = app.cfg.goalFx && !quietNow();
    if (r.shootout && !so) logf("Shootout!");
    so = r.shootout;
    if (!so) app.shootoutHidden = false;
    app.shootout = so && show && app.cfg.shootoutFx;
    if (r.ev & EV_GOAL) {
      logf("GOAL! Oilers %d, opponent %d", s.us, s.them);
      if (show) startShow(Show::Goal);
    }
    if (r.ev & EV_WIN) {
      logf("Oilers win %d-%d!", s.us, s.them);
      if (show) {
        if (app.show == Show::Goal) app.winPending = true;  // overtime winner: goal first, then the party
        else startShow(Show::Win);
      }
    }
    if (r.ev & EV_LOSS) logf("Final: Oilers lost %d-%d", s.us, s.them);
  }
}

// ---------------- other lamps on this network ----------------
// Every lamp checks the scores by itself. Whichever sees news first tells the others, so they
// light up together. Each still uses its own settings, stream delay and skipped games.
static WiFiUDP udp;
static bool udpOn = false;

static uint32_t lampId() {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  return (uint32_t)mac[2] << 24 | (uint32_t)mac[3] << 16 | (uint32_t)mac[4] << 8 | mac[5];
}

static void tellPeers(uint32_t game, const Sample *s) {
  if (!udpOn) return;
  PeerMsg m;
  m.type = 1;
  m.from = lampId();
  { Lock l; strlcpy(m.name, app.cfg.name, sizeof m.name); strlcpy(m.host, app.host, sizeof m.host); }
  if (s) m.setScore(game, *s);
  for (int i = 0; i < (s ? 2 : 1); i++) {  // broadcasts can get lost, so scores go twice
    udp.beginPacket(WiFi.broadcastIP(), PEER_PORT);
    udp.write((const uint8_t *)&m, sizeof m);
    udp.endPacket();
  }
}

static void heardPeer(const PeerMsg &m, const IPAddress &ip) {
  {
    Lock l;
    Peer *slot = &app.peers[0];
    for (Peer &p : app.peers) {
      if (p.id == m.from) { slot = &p; break; }
      if (p.seen < slot->seen) slot = &p;  // free or oldest
    }
    if (slot->id != m.from) logf("Found another lamp at %s", ip.toString().c_str());
    slot->id = m.from;
    slot->seen = millis();
    strlcpy(slot->name, m.name, sizeof slot->name);
    strlcpy(slot->host, m.host, sizeof slot->host);
    strlcpy(slot->ip, ip.toString().c_str(), sizeof slot->ip);
  }
  if (m.type == 2 && m.game && m.game == app.activeGame && m.game == tracker.gameId) applySample(m.game, m.score());
}

static void peers() {
  static uint32_t helloAt = 0;
  if (!udpOn) {
    udpOn = udp.begin(PEER_PORT);
    if (!udpOn) return;
    helloAt = millis() - 60000;
  }
  for (int i = 0; i < 20 && udp.parsePacket() > 0; i++) {
    uint8_t buf[256];
    const int n = udp.read(buf, sizeof buf);
    PeerMsg m;
    if (n > 0 && readPeer(buf, n, lampId(), m)) heardPeer(m, udp.remoteIP());
  }
  if (millis() - helloAt > 30000) { helloAt = millis(); tellPeers(0, nullptr); }
  Lock l;
  for (Peer &p : app.peers) if (p.id && millis() - p.seen > 100000) p = Peer();  // unplugged
}

static bool pollScore(uint32_t id) {
  MemSink body(400 * 1024);
  const int code = fetch(String(NHL_API) + "/gamecenter/" + id + "/boxscore", body);
  if (code != 200) { nhlFailed(code, false); return false; }
  Sample s;
  if (!parseBoxscore(body.buf, body.len, TEAM, s)) { nhlFailed(body.len, true); return false; }
  nhlOk();
  applySample(id, s);
  tellPeers(id, &s);
  return true;
}

static void hockey() {
  static uint32_t nextSched = 0, nextPoll = 0, finishedId = 0, lastActive = 0;
  static bool useWeek = false;
  const uint32_t ms = millis();
  const time_t now = time(nullptr);

  updateGameDays();

  // Pick the game to follow: the first one not finished, not postponed and not skipped
  Game g;
  time_t schedAt;
  {
    Lock l;
    schedAt = app.schedAt;
    for (int i = 0; i < app.gameCount; i++) {
      const Game &x = app.games[i];
      if (x.off || x.done || x.id == finishedId || isSkipped(x.id) || x.start + 6 * 3600 < now) continue;
      if (!g.id || x.start < g.start) g = x;
    }
  }
  const long toStart = g.id ? (long)(g.start - now) : 0x7fffffff;
  const bool active = g.id && toStart <= 600;

  // Refresh the schedule every 3 hours, and once more shortly before a game in case it moved
  const bool preGame = g.id && !active && toStart < 1500 && schedAt < g.start - 1500;
  const bool late = active && tracker.last.phase == Phase::Pre && toStart < -1800 && now - schedAt > 1800;
  static uint32_t lastTry = 0;
  const bool due = (int32_t)(ms - nextSched) >= 0;
  if (due || ((preGame || late) && ms - lastTry > 300000)) {
    if (preGame || late || now - schedAt >= 3 * 3600 || !app.schedLoaded) {
      lastTry = ms;
      const bool ok = loadSchedule(useWeek ? "/club-schedule/" TEAM "/week/now" : "/club-schedule-season/" TEAM "/now");
      if (!ok) useWeek = !useWeek;  // the small weekly list is the backup
      nextSched = millis() + (ok ? (useWeek ? 30 : 180) * 60000UL : min(nhlFails, 5) * 60000UL);
      if (ok) useWeek = false;
      return;
    }
    nextSched = ms + 60000;
  }

  if (active && g.id != lastActive) {
    if (tracker.gameId != g.id) tracker.reset(g.id);
    nextPoll = ms;
    logf("Following the game against %s", g.opp);
  }
  if (!active && lastActive) {
    Lock l;
    if (tracker.finished && !pending.empty()) return;  // the stream hasn't caught up with the ending yet
    pending.clear();
    if (tracker.finished) for (int i = 0; i < app.gameCount; i++) if (app.games[i].id == lastActive) app.games[i].done = true;
    logf("Stopped following the game");
    tracker.reset(0);
    app.shootout = app.shootoutHidden = false;
  }
  lastActive = active ? g.id : 0;
  {
    Lock l;
    if (active && app.activeGame != g.id) app.score = Sample();
    app.activeGame = active ? g.id : 0;
  }
  if (active && tracker.finished) { finishedId = g.id; return; }  // may have come from another lamp
  if (!active || (int32_t)(ms - nextPoll) < 0) return;

  const bool ok = pollScore(g.id);
  nextPoll = millis() + pollSeconds(ok ? tracker.last : Sample(), (long)(g.start - time(nullptr)), ok ? 0 : nhlFails) * 1000;
  if (tracker.finished) finishedId = g.id;
}

// ---------------- updates from GitHub ----------------
static void updateMsg(const char *m) {
  Lock l;
  strlcpy(app.updateStatus, m, sizeof app.updateStatus);
}

static void updates() {
  static uint32_t nextCheck = 90000;
  static String url, sha;
  static size_t size = 0;
  bool check, install, autoOn, busy;
  time_t nextGame = 0;
  {
    Lock l;
    check = app.updateCheck;
    install = app.updateInstall;
    autoOn = app.cfg.autoUpdate;
    busy = app.activeGame || app.show != Show::None;
    app.updateCheck = app.updateInstall = false;
    const time_t now = time(nullptr);
    for (int i = 0; i < app.gameCount; i++)
      if (!app.games[i].done && !app.games[i].off && app.games[i].start > now - 3600 && (!nextGame || app.games[i].start < nextGame)) nextGame = app.games[i].start;
  }
  if (!check && !install && !((int32_t)(millis() - nextCheck) >= 0 && !busy)) return;
  nextCheck = millis() + 12 * 3600000UL;

  if (!install || url.isEmpty()) {
    MemSink body(8192);
    const int code = fetch("https://github.com/" GITHUB_REPO "/releases/latest/download/manifest.json", body);
    if (code != 200) {
      updateMsg(code == 404 ? "No updates published yet" : "Could not reach GitHub, will try again later");
      return;
    }
    JsonDocument d;
    if (deserializeJson(d, body.buf, body.len) || !d["version"].is<const char *>() || strlen(d["sha256"] | "") != 64) {
      updateMsg("The update information could not be read");
      return;
    }
    const char *v = d["version"];
    const String bad = wifiPrefs.getString("badver", "");
    Lock l;
    if (!versionNewer(v, FW_VERSION)) {
      app.updateVersion[0] = 0;
      url = "";
      setErr(ERR_UPDATE, false);
      updateMsg("Up to date");
      return;
    }
    strlcpy(app.updateVersion, v, sizeof app.updateVersion);
    url = "https://github.com/" GITHUB_REPO "/releases/download/v" + String(v) + "/firmware.bin";
    sha = d["sha256"].as<const char *>();
    size = d["size"] | 0u;
    if (bad == v && !install) {
      updateMsg("The new version did not start properly last time, so it is being skipped");
      return;
    }
    updateMsg("An update is available");
    nextCheck = millis() + 3600000UL;  // look again hourly until it is installed at night
  }

  // Automatic installs happen between 3 and 6 in the morning, never near a game
  const int m = minutesNow();
  const bool night = m >= 180 && m < 360 && (!nextGame || nextGame - time(nullptr) > 7200);
  if (!install && !(autoOn && night)) return;
  if (busy) { updateMsg("Waiting until the game is over"); return; }

  logf("Installing version %s", app.updateVersion);
  { Lock l; app.updating = true; app.updateProgress = 0; }
  updateMsg("Installing...");
  http.end();
  tls.stop();
  httpHost = "";
  tls.setCACertBundle(caBundleStart, caBundleEnd - caBundleStart);
  String fail;
  {
    HTTPClient h;
    h.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    h.setConnectTimeout(10000);
    h.setTimeout(15000);
    h.setUserAgent("OilersGoalLight/" FW_VERSION);
    const int code = h.begin(tls, url) ? h.GET() : -100;
    const int total = h.getSize();
    if (code != 200) fail = "download failed (" + String(code) + ")";
    else if (total <= 0 || (size && (size_t)total != size)) fail = "wrong file size";
    else if (!Update.begin(total)) fail = "not enough space";
    else {
      mbedtls_sha256_context ctx;
      mbedtls_sha256_init(&ctx);
      mbedtls_sha256_starts(&ctx, 0);
      static uint8_t buf[4096];
      NetworkClient *st = h.getStreamPtr();
      int got = 0;
      uint32_t lastData = millis();
      while (got < total && fail.isEmpty()) {
        const int n = st->read(buf, min((int)sizeof buf, total - got));
        if (n > 0) {
          mbedtls_sha256_update(&ctx, buf, n);
          if (Update.write(buf, n) != (size_t)n) fail = "could not write to memory";
          got += n;
          lastData = millis();
          netBeat = lastData;
          app.updateProgress = got * 100LL / total;
        } else {
          if (millis() - lastData > 20000) fail = "download stopped";
          delay(5);
        }
      }
      uint8_t hash[32];
      mbedtls_sha256_finish(&ctx, hash);
      mbedtls_sha256_free(&ctx);
      char hex[65];
      for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
      if (fail.isEmpty() && !sha.equalsIgnoreCase(hex)) fail = "file was damaged";
      if (fail.isEmpty()) {
        wifiPrefs.putString("trying", app.updateVersion);
        if (!Update.end(true)) { fail = "could not finish"; wifiPrefs.remove("trying"); }
      } else {
        Update.abort();
      }
    }
    h.end();
  }
  tls.stop();
  Lock l;
  app.updating = false;
  if (fail.isEmpty()) {
    updateMsg("Installed, restarting");
    logf("Update installed, restarting");
    app.restart = true;
  } else {
    logf("Update failed: %s", fail.c_str());
    snprintf(app.updateStatus, sizeof app.updateStatus, "Update failed: %s", fail.c_str());
    setErr(ERR_UPDATE, true);
    url = "";
  }
}

// ---------------- Wi-Fi ----------------
static void applyHost() {  // the name routers see
  Lock l;
  hostFromName(app.cfg.name, app.host);
  WiFi.setHostname(app.host);
}

static void startName() {  // http://oilers-lamp.local, also during setup
  MDNS.end();
  if (MDNS.begin(app.host)) MDNS.addService("http", "tcp", 80);
}

// The setup network keeps its simple name (it is in the printed manual) unless another lamp
// nearby is already using it. The short wait differs per lamp, in case two are plugged in together.
static void pickApName() {
  const uint32_t id = lampId();
  vTaskDelay(pdMS_TO_TICKS((id % 8) * 700));
  const int n = WiFi.scanNetworks(false, false, false, 120);
  bool taken = false;
  for (int i = 0; i < n; i++) taken |= WiFi.SSID(i) == SETUP_AP;
  WiFi.scanDelete();
  Lock l;
  if (taken) snprintf(app.apName, sizeof app.apName, "%s-%04X", SETUP_AP, (unsigned)(id & 0xFFFF));
  else strlcpy(app.apName, SETUP_AP, sizeof app.apName);
}

static void apStart(bool first) {
  pickApName();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(app.apName);
  WiFi.AP.enableDhcpCaptivePortal();  // tells newer phones where the setup page is
  startName();
  Lock l;
  app.apOn = true;
  app.firstSetup = first;
  app.net = NetState::Setup;
  logf("Setup network \"%s\" is on", app.apName);
}

static void apStop() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  Lock l;
  app.apOn = false;
}

static void join(const char *ssid, const char *pass) {
  applyHost();
  WiFi.disconnect();
  delay(100);
  WiFi.begin(ssid, *pass ? pass : nullptr);
}

static void wifiLoop() {
  static uint32_t downSince = 0, tryAt = 0, onlineAt = 0, requestAt = 0;
  static bool wasUp = false;
  const uint32_t ms = millis();
  const bool up = WiFi.status() == WL_CONNECTED;

  bool request, forget;
  { Lock l; request = app.wifiRequest; forget = app.forgetWifi; app.wifiRequest = false; }

  if (forget) {
    wifiPrefs.remove("ssid");
    wifiPrefs.remove("pass");
    Lock l;
    app.forgetWifi = false;
    app.restart = true;
    return;
  }
  if (request) {
    char s[33], p[65];
    { Lock l; strlcpy(s, app.newSsid, sizeof s); strlcpy(p, app.newPass, sizeof p); app.wifiResult = 1; }
    logf("Trying Wi-Fi \"%s\"", s);
    join(s, p);
    requestAt = ms ? ms : 1;
    wasUp = false;
    return;
  }
  if (requestAt) {  // testing details typed on the setup page
    Lock l;
    if (up && ms - requestAt > 1500 && WiFi.SSID() == app.newSsid) {
      strlcpy(savedSsid, app.newSsid, sizeof savedSsid);
      strlcpy(savedPass, app.newPass, sizeof savedPass);
      wifiPrefs.putString("ssid", savedSsid);
      wifiPrefs.putString("pass", savedPass);
      memset(app.newPass, 0, sizeof app.newPass);
      app.wifiResult = 2;
      requestAt = 0;
    } else if (ms - requestAt > 25000) {
      logf("Could not join \"%s\"", app.newSsid);
      app.wifiResult = 3;
      requestAt = 0;
      WiFi.disconnect();
      if (*savedSsid) { join(savedSsid, savedPass); tryAt = ms; }
    }
    if (requestAt) return;
  }

  if (up) {
    if (!wasUp) {
      wasUp = true;
      onlineAt = ms;
      downSince = 0;
      WiFi.setAutoReconnect(true);
      startName();
      { Lock l; configTzTime(app.cfg.tz, "pool.ntp.org", "time.google.com", "time.cloudflare.com"); }
      logf("Connected to \"%s\", address %s", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
      setErr(ERR_WIFI, false);
    }
    // the setup network stays on for a bit so the phone can show the "it worked" page
    if (app.apOn && ms - onlineAt > 120000) apStop();
    Lock l;
    app.net = NetState::Online;
    app.firstSetup = false;
    strlcpy(app.ssid, WiFi.SSID().c_str(), sizeof app.ssid);
    strlcpy(app.ip, WiFi.localIP().toString().c_str(), sizeof app.ip);
    app.rssi = WiFi.RSSI();
    return;
  }

  // not connected
  if (wasUp) { wasUp = false; logf("Wi-Fi connection lost"); }
  { Lock l; app.ip[0] = 0; if (app.net == NetState::Online) app.net = app.apOn ? NetState::Setup : NetState::Connecting; }
  if (!*savedSsid) {
    if (!app.apOn) apStart(true);
    return;
  }
  if (!downSince) { downSince = ms ? ms : 1; tryAt = ms; }
  if (ms - downSince > 40000) setErr(ERR_WIFI, true);
  if (ms - downSince > 180000 && !app.apOn) {  // new router? Offer the setup page, but keep trying the old one
    WiFi.setAutoReconnect(false);
    apStart(false);
    tryAt = ms;
  }
  const uint32_t every = app.apOn ? 120000 : 30000;
  if (ms - tryAt > every && !(app.apOn && WiFi.softAPgetStationNum())) {  // don't disturb someone using the setup page
    tryAt = ms;
    join(savedSsid, savedPass);
  }
}

void netTask(void *) {
  wifiPrefs.begin("wifi");
  strlcpy(savedSsid, wifiPrefs.getString("ssid", "").c_str(), sizeof savedSsid);
  strlcpy(savedPass, wifiPrefs.getString("pass", "").c_str(), sizeof savedPass);
  // Did the last update survive? If not, remember not to install that version again.
  const String trying = wifiPrefs.getString("trying", "");
  if (trying.length()) {
    if (trying != FW_VERSION) {
      wifiPrefs.putString("badver", trying);
      logf("Version %s did not work, went back to " FW_VERSION, trying.c_str());
      setErr(ERR_UPDATE, true);
      wifiPrefs.remove("trying");
    }  // else: main.cpp clears it once this version has proven itself
  }
  WiFi.persistent(false);
  applyHost();
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  if (*savedSsid) {
    { Lock l; app.net = NetState::Connecting; }
    join(savedSsid, savedPass);
  }
  uint32_t clockSince = 0;
  for (;;) {
    netBeat = millis();
    wifiLoop();
    if (WiFi.status() != WL_CONNECTED && udpOn) { udp.stop(); udpOn = false; }
    if (WiFi.status() == WL_CONNECTED && !app.restart) {
      peers();
      if (clockOk()) {
        setErr(ERR_CLOCK, false);
        hockey();
        updates();
      } else {
        if (!clockSince) clockSince = millis();
        if (millis() - clockSince > 60000) {
          const bool net = internetWorks();
          setErr(ERR_INTERNET, !net);
          setErr(ERR_CLOCK, net);
          clockSince = millis();
          Lock l;
          configTzTime(app.cfg.tz, "pool.ntp.org", "time.google.com", "time.cloudflare.com");
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}
