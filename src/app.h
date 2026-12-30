#pragma once
#include <Arduino.h>
#include <Network.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "config.h"
#include "effects.h"
#include "game_tracker.h"
#include "nhl_parse.h"
#include "peers.h"
#include "ring.h"
#include "schedule.h"

// ---------------- settings (saved in flash) ----------------
static constexpr int MAX_SKIP = 8;
struct Settings {
  bool goalFx = true;          // celebrate goals and wins
  bool shootoutFx = true;
  Look look;                   // everyday look of the ring
  uint8_t bright = 50;         // % for everyday looks
  uint8_t goalBright = 90;     // % for goal/win shows
  uint16_t winSecs = 120;
  uint8_t lampMode = LAMP_MANUAL;
  uint16_t lampOn = 17 * 60, lampOff = 23 * 60;
  bool quiet = false;
  uint16_t quietFrom = 23 * 60, quietTo = 7 * 60;
  bool autoUpdate = true;
  bool okLight = true;         // green "all good" blink on the board LED
  char tz[48] = DEFAULT_TZ;
  char tzName[40] = DEFAULT_TZ_NAME;
  uint32_t skip[MAX_SKIP] = {0};
  // Only ever ADD new settings here at the end, so saved settings survive updates.
  uint8_t goalDelay = 0;       // seconds, for delayed internet streams
  uint8_t stripMode = LAMP_MANUAL;
  uint16_t stripOn = 17 * 60, stripOff = 23 * 60;
  Look gameLook;               // ring on game days, when stripMode is LAMP_GAMEDAYS
  uint8_t spare[3] = {0};      // version 1.1 saved unused bytes here
  char name[NAME_MAX_BYTES + 1] = "";  // for homes with more than one lamp
};
static_assert(offsetof(Settings, name) == 156, "saved settings layout changed");

struct Peer { uint32_t id = 0, seen = 0; char name[NAME_MAX_BYTES + 1] = "", host[32] = "", ip[16] = ""; };
static constexpr int MAX_PEERS = 8;

static_assert(sizeof(Look) == 3 && offsetof(Settings, goalDelay) == 144, "saved settings layout changed");

// ---------------- error codes = number of red blinks ----------------
enum Err : uint8_t { ERR_WIFI = 1, ERR_INTERNET, ERR_NHL_DOWN, ERR_NHL_FORMAT, ERR_CLOCK, ERR_UPDATE, ERR_COUNT };

enum class Show : uint8_t { None, Goal, Win, Shootout, FxOn, FxOff };
enum class NetState : uint8_t { Starting, Setup, Connecting, Online };

static constexpr int MAX_GAMES = 130;

struct App {
  Settings cfg;
  bool cfgDirty = false;
  uint32_t cfgDirtyAt = 0;

  bool lampOn = false;
  bool lampDirty = false;
  Ring ring;

  // shows
  Show show = Show::None;
  uint32_t showAt = 0, showLen = 0, showSeed = 0;
  bool winPending = false;
  bool shootout = false;       // a real shootout is on
  bool shootoutHidden = false; // stopped by the button
  uint32_t holdMs = 0;         // effects button being held (for the countdown)

  // network
  NetState net = NetState::Starting;
  bool firstSetup = false, apOn = false;
  char ssid[33] = "", ip[16] = "";
  int rssi = 0;
  char host[32] = "oilers-lamp", apName[33] = SETUP_AP;
  Peer peers[MAX_PEERS];       // other lamps on this network
  char newSsid[33] = "", newPass[65] = "";
  bool wifiRequest = false, forgetWifi = false;
  uint8_t wifiResult = 0;      // 0 none, 1 trying, 2 ok, 3 failed

  // hockey
  Game games[MAX_GAMES];
  int gameCount = 0;
  bool schedLoaded = false;
  time_t schedAt = 0;
  uint32_t activeGame = 0;     // being tracked right now
  Sample score;
  time_t lastScoreAt = 0;
  bool gameToday = false, gameYesterday = false;

  // errors & updates
  bool err[ERR_COUNT] = {false};
  time_t errSince[ERR_COUNT] = {0};
  bool updating = false;
  int updateProgress = 0;
  bool updateCheck = false, updateInstall = false;
  char updateVersion[16] = "", updateStatus[80] = "Not checked yet";
  bool restart = false;
};

extern App app;
extern SemaphoreHandle_t appLock;
struct Lock {
  Lock() { xSemaphoreTakeRecursive(appLock, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(appLock); }
};

void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void setErr(Err e, bool on);
void saveSoon();                       // settings changed
void setLamp(bool on);
void startShow(Show s, uint32_t len = 0);
void stopShow();
bool clockOk();
int minutesNow();
extern volatile uint32_t netBeat;      // proves the network task is alive

struct LogLine { time_t at; char text[88]; };
static constexpr int LOG_LINES = 40;
extern LogLine logBuf[LOG_LINES];
extern uint32_t logCount;

void ledsBegin();
void ledsTask(void *);
void netTask(void *);
void revealScores();                  // applies score news once the stream delay has passed
void webBegin();
void webLoop();
