#pragma once
// Several lamps on one network: names, and the small messages they send each other. No hardware code.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "game_tracker.h"

static constexpr int NAME_MAX_BYTES = 24;
static constexpr uint16_t PEER_PORT = 45454;

// Tidies a typed name: no control characters, no spaces at the ends, never cut in the middle of a letter.
inline void cleanName(const char *in, char *out) {
  int n = 0;
  while (*in == ' ') in++;
  for (; *in && n < NAME_MAX_BYTES; in++)
    if ((uint8_t)*in >= 32 && *in != 127) out[n++] = *in;
  if (*in) {  // cut: drop a half-copied UTF-8 letter
    int s = n;
    while (s > 0 && ((uint8_t)out[s - 1] & 0xC0) == 0x80) s--;
    if (s > 0 && (uint8_t)out[s - 1] >= 0xC0) {
      const uint8_t lead = out[s - 1];
      const int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
      if (n - (s - 1) < need) n = s - 1;
    }
  }
  while (n > 0 && out[n - 1] == ' ') n--;
  out[n] = 0;
}

// "Basement" -> "oilers-basement". No name -> "oilers-lamp". out needs 32 bytes.
inline void hostFromName(const char *name, char *out) {
  char s[NAME_MAX_BYTES + 1];
  int n = 0;
  for (; *name && n < NAME_MAX_BYTES; name++) {
    char c = *name;
    if (c >= 'A' && c <= 'Z') c += 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) s[n++] = c;
    else if (c != '\'' && !((uint8_t)c & 0x80) && n && s[n - 1] != '-') s[n++] = '-';
  }
  while (n && s[n - 1] == '-') n--;
  s[n] = 0;
  snprintf(out, 32, "oilers-%s", n ? s : "lamp");
}

struct __attribute__((packed)) PeerMsg {
  char magic[4] = {'O', 'G', 'L', '1'};
  uint8_t type = 0;            // 1 = hello, 2 = hello + score
  uint32_t from = 0;           // which lamp
  char name[NAME_MAX_BYTES + 1] = "";
  char host[32] = "";
  uint32_t game = 0;
  uint8_t us = 0, them = 0, phase = 0, period = 0, flags = 0;

  void setScore(uint32_t id, const Sample &s) {
    type = 2;
    game = id;
    us = s.us; them = s.them; phase = (uint8_t)s.phase; period = s.period;
    flags = s.shootout | s.intermission << 1;
  }
  Sample score() const {
    Sample s;
    s.phase = (Phase)phase;
    s.us = us; s.them = them; s.period = period;
    s.shootout = flags & 1; s.intermission = flags & 2;
    return s;
  }
};

// False for anything that isn't a well-formed message from another lamp.
inline bool readPeer(const uint8_t *buf, size_t len, uint32_t me, PeerMsg &m) {
  if (len < sizeof m || memcmp(buf, "OGL1", 4)) return false;
  memcpy((void *)&m, buf, sizeof m);
  m.name[sizeof m.name - 1] = m.host[sizeof m.host - 1] = 0;
  if (m.from == me || (m.type != 1 && m.type != 2) || m.phase > (uint8_t)Phase::Over) return false;
  if (strncmp(m.host, "oilers-", 7)) return false;
  for (const char *p = m.host; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
  char tidy[NAME_MAX_BYTES + 1];
  cleanName(m.name, tidy);
  memcpy(m.name, tidy, sizeof tidy);
  return m.type == 1 || (m.us < 40 && m.them < 40);
}
