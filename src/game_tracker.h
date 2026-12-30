#pragma once
// Decides when something worth celebrating happened. No hardware code in here,
// so it is tested on a computer (see test/).
#include <stdint.h>
#include <string.h>

enum class Phase : uint8_t { Unknown, Pre, Live, Over };

inline Phase phaseFromState(const char *s) {
  if (!s) return Phase::Unknown;
  if (!strcmp(s, "FUT") || !strcmp(s, "PRE")) return Phase::Pre;
  if (!strcmp(s, "LIVE") || !strcmp(s, "CRIT")) return Phase::Live;
  if (!strcmp(s, "OVER") || !strcmp(s, "FINAL") || !strcmp(s, "OFF")) return Phase::Over;
  return Phase::Unknown;
}

struct Sample {
  Phase phase = Phase::Unknown;
  int us = 0, them = 0;
  int period = 0;
  bool shootout = false;
  bool intermission = false;
};

enum : uint8_t { EV_NONE = 0, EV_GOAL = 1, EV_WIN = 2, EV_LOSS = 4 };

class GameTracker {
 public:
  uint32_t gameId = 0;
  Sample last;
  bool finished = false;

  void reset(uint32_t id) {
    gameId = id;
    last = Sample();
    finished = witnessed_ = false;
    base_ = -1;
    drops_ = 0;
    lastMs_ = 0;
  }

  // Feed one answer from the score feed. Returns EV_ flags.
  uint8_t onSample(uint32_t id, const Sample &s, uint32_t nowMs) {
    if (id != gameId) reset(id);
    if (finished || s.phase == Phase::Unknown) return EV_NONE;
    const bool first = base_ < 0;
    const uint32_t gap = first ? 0 : nowMs - lastMs_;
    lastMs_ = nowMs;
    last = s;

    if (s.phase == Phase::Pre) {
      base_ = 0;
      witnessed_ = true;
      return EV_NONE;
    }

    uint8_t ev = EV_NONE;
    if (first || gap > SYNC_GAP_MS) {
      // Just switched on, or back after an outage: catch up quietly, no late celebration.
      base_ = s.us;
      drops_ = 0;
    } else if (s.us > base_) {
      if (!s.shootout) ev |= EV_GOAL;  // the extra "goal" for a shootout win is not a goal
      base_ = s.us;
      drops_ = 0;
    } else if (s.us < base_) {
      // Either a goal was called back, or an out-of-date server answered. Only believe it
      // after several answers in a row, so a flickering feed can't celebrate one goal twice.
      // (Other lamps share their answers too, so it also has to last a while.)
      if (!drops_++) dropAt_ = nowMs;
      if (drops_ >= 3 && nowMs - dropAt_ >= 20000) { base_ = s.us; drops_ = 0; }
    } else {
      drops_ = 0;
    }
    if (s.phase == Phase::Live) witnessed_ = true;

    if (s.phase == Phase::Over && s.us != s.them) {  // still tied = shootout result not posted yet
      finished = true;
      if (witnessed_ && gap <= RESULT_GAP_MS) ev |= s.us > s.them ? EV_WIN : EV_LOSS;
    }
    return ev;
  }

  // The shootout animation runs while this is true.
  bool inShootout(uint32_t nowMs) const {
    return !finished && base_ >= 0 && last.shootout && last.phase != Phase::Pre && nowMs - lastMs_ < SYNC_GAP_MS;
  }

 private:
  static constexpr uint32_t SYNC_GAP_MS = 3 * 60 * 1000;
  static constexpr uint32_t RESULT_GAP_MS = 15 * 60 * 1000;
  int base_ = -1;
  int drops_ = 0;
  uint32_t dropAt_ = 0;
  bool witnessed_ = false;
  uint32_t lastMs_ = 0;
};

// Seconds until the next score check. secsToStart is negative once the start time has passed.
inline uint32_t pollSeconds(const Sample &s, long secsToStart, int failures) {
  if (failures > 0) return failures < 3 ? 10 : failures < 6 ? 30 : 60;
  switch (s.phase) {
    case Phase::Live: return s.intermission ? 30 : 10;
    case Phase::Over: return 15;
    default: return secsToStart > 60 ? 60 : 20;
  }
}

// Holds each answer back for the chosen stream delay, so nothing (lights, score on the page)
// gets ahead of the picture. Strictly in order.
struct Reveal { uint32_t at = 0; Sample s; uint8_t ev = 0; bool shootout = false; };
class RevealQueue {
 public:
  void push(const Reveal &r) {
    if (n_ == SIZE) {  // can't really happen; never lose a goal if it does
      q_[(head_ + 1) % SIZE].ev |= q_[head_].ev;
      drop();
    }
    q_[(head_ + n_++) % SIZE] = r;
  }
  bool pop(uint32_t now, uint32_t delayMs, Reveal &out) {
    if (!n_ || now - q_[head_].at < delayMs) return false;
    out = q_[head_];
    drop();
    return true;
  }
  bool empty() const { return n_ == 0; }
  void clear() { n_ = 0; }

 private:
  static constexpr int SIZE = 32;
  void drop() { head_ = (head_ + 1) % SIZE; n_--; }
  Reveal q_[SIZE];
  int head_ = 0, n_ = 0;
};
