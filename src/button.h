#pragma once
// One push button: clicks, double/triple clicks and holds. No hardware code.
#include <stdint.h>

class Button {
 public:
  enum Event : uint8_t { None, Click1, Click2, Click3, HoldRelease, LongHold };
  uint32_t heldMs = 0;  // how long it has been held right now (0 = not held)

  Event update(bool down, uint32_t now) {
    if (down != raw_) { raw_ = down; rawAt_ = now; }
    if (raw_ != stable_ && now - rawAt_ >= 25) {
      stable_ = raw_;
      if (stable_) {
        downAt_ = now;
        longSent_ = false;
      } else {
        const uint32_t len = now - downAt_;
        upAt_ = now;
        heldMs = 0;
        if (longSent_) { clicks_ = 0; return None; }
        if (len >= HOLD_MS) {
          clicks_ = 0;
          return len < CANCEL_MS ? HoldRelease : None;  // let go during the countdown = cancel
        }
        clicks_++;
      }
    }
    if (stable_) {
      heldMs = now - downAt_;
      if (heldMs >= LONG_MS && !longSent_) { longSent_ = true; clicks_ = 0; return LongHold; }
      return None;
    }
    if (clicks_ && now - upAt_ > GAP_MS) {
      const uint8_t c = clicks_;
      clicks_ = 0;
      return c == 1 ? Click1 : c == 2 ? Click2 : Click3;
    }
    return None;
  }

  static constexpr uint32_t GAP_MS = 350, HOLD_MS = 2000, CANCEL_MS = 4000, LONG_MS = 10000;

 private:
  bool raw_ = false, stable_ = false, longSent_ = false;
  uint8_t clicks_ = 0;
  uint32_t rawAt_ = 0, downAt_ = 0, upAt_ = 0;
};
