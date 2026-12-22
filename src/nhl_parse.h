#pragma once
// Reads the NHL's answers. No hardware code, tested on a computer.
#include <ArduinoJson.h>
#include <string.h>
#include "game_tracker.h"
#include "schedule.h"

struct Game {
  uint32_t id = 0;
  int64_t start = 0;
  char opp[4] = "";
  bool home = false;
  bool off = false;   // postponed or cancelled
  bool done = false;
};

// Returns the number of games, or -1 if the data doesn't look right.
inline int parseSchedule(const char *buf, size_t len, const char *team, Game *list, int maxGames) {
  JsonDocument filter;
  JsonObject f = filter["games"].add<JsonObject>();
  for (const char *k : {"id", "startTimeUTC", "gameState", "gameScheduleState"}) f[k] = true;
  f["awayTeam"]["abbrev"] = true;
  f["homeTeam"]["abbrev"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, buf, len, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(20))) return -1;
  if (!doc["games"].is<JsonArray>()) return -1;
  int n = 0, bad = 0;
  for (JsonObject g : doc["games"].as<JsonArray>()) {
    if (n >= maxGames) break;
    Game x;
    x.id = g["id"] | 0u;
    x.start = parseUtc(g["startTimeUTC"].as<const char *>());
    const char *home = g["homeTeam"]["abbrev"] | "", *away = g["awayTeam"]["abbrev"] | "";
    x.home = !strcmp(home, team);
    if (!x.id || !x.start || (!x.home && strcmp(away, team))) { bad++; continue; }
    strncpy(x.opp, x.home ? away : home, sizeof x.opp - 1);
    const char *ss = g["gameScheduleState"] | "OK";
    x.off = !strcmp(ss, "PPD") || !strcmp(ss, "CNCL") || !strcmp(ss, "SUSP");
    x.done = phaseFromState(g["gameState"].as<const char *>()) == Phase::Over;
    list[n++] = x;
  }
  return !n && bad ? -1 : n;
}

inline bool parseBoxscore(const char *buf, size_t len, const char *team, Sample &s) {
  JsonDocument filter;
  for (const char *k : {"gameState", "periodDescriptor", "gameOutcome", "clock"}) filter[k] = true;
  for (const char *k : {"awayTeam", "homeTeam"}) { filter[k]["abbrev"] = true; filter[k]["score"] = true; }
  JsonDocument d;
  if (deserializeJson(d, buf, len, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(20))) return false;
  s.phase = phaseFromState(d["gameState"].as<const char *>());
  const bool home = !strcmp(d["homeTeam"]["abbrev"] | "", team), away = !strcmp(d["awayTeam"]["abbrev"] | "", team);
  if (s.phase == Phase::Unknown || home == away) return false;
  JsonVariant us = d[home ? "homeTeam" : "awayTeam"]["score"], them = d[home ? "awayTeam" : "homeTeam"]["score"];
  if (s.phase != Phase::Pre && (!us.is<int>() || !them.is<int>())) return false;
  s.us = us | 0;
  s.them = them | 0;
  s.period = d["periodDescriptor"]["number"] | 0;
  s.shootout = !strcmp(d["periodDescriptor"]["periodType"] | "", "SO") || !strcmp(d["gameOutcome"]["lastPeriodType"] | "", "SO");
  s.intermission = d["clock"]["inIntermission"] | false;
  return true;
}
