#pragma once
// Clock helpers: lamp timer, quiet hours, dates. No hardware code.
#include <stdint.h>
#include <stdio.h>
#include <time.h>

inline bool inWindow(int now, int on, int off) {
  if (on == off) return false;
  return on < off ? (now >= on && now < off) : (now >= on || now < off);
}

enum : uint8_t { LAMP_MANUAL = 0, LAMP_DAILY = 1, LAMP_GAMEDAYS = 2 };

// Should the timer have the lamp on right now? Times are minutes after midnight.
inline bool lampShouldBeOn(uint8_t mode, int now, int on, int off, bool gameToday, bool gameYesterday) {
  if (mode == LAMP_DAILY) return inWindow(now, on, off);
  if (mode == LAMP_GAMEDAYS) {
    if (!inWindow(now, on, off)) return false;
    return (on > off && now < off) ? gameYesterday : gameToday;  // past midnight still belongs to game night
  }
  return false;
}

// "2026-12-27T23:00:00Z" -> unix time, 0 if it can't be read
inline int64_t parseUtc(const char *s) {
  int y, m, d, h, mi, se;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &m, &d, &h, &mi, &se) != 6) return 0;
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (era * 146097 + (int64_t)doe - 719468) * 86400 + h * 3600 + mi * 60 + se;
}

// True if a > b for versions like 1.4.10
inline bool versionNewer(const char *a, const char *b) {
  int x[3] = {0}, y[3] = {0};
  if (sscanf(a, "%d.%d.%d", &x[0], &x[1], &x[2]) < 1) return false;
  sscanf(b, "%d.%d.%d", &y[0], &y[1], &y[2]);
  for (int i = 0; i < 3; i++)
    if (x[i] != y[i]) return x[i] > y[i];
  return false;
}
