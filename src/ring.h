#pragma once
// What the light ring shows, and how the timer, button and page share control of it.
// The button and page always win until the timer's next on or off time. No hardware code.
#include "effects.h"

struct Look { uint8_t mode = MODE_ANIM, solid = 0, anim = 0; };

struct Ring {
  bool lit = true;         // the timer can switch the ring off without forgetting the chosen look
  bool gameLook = false;   // showing the game day look instead of the everyday one
  bool cycledOff = false;  // switched off by stepping through the modes with the button

  Look shown(const Look &own, const Look &game) const {
    Look l = gameLook ? game : own;
    if (!lit) l.mode = MODE_OFF;
    return l;
  }
  // one press: colour -> animated -> warm -> off
  void next(Look &own, const Look &game, bool timer) {
    if (!timer) { own.mode = (own.mode + 1) % MODE_COUNT; return; }
    if (!lit) {
      if (cycledOff || own.mode == MODE_OFF) own.mode = MODE_SOLID;
      lit = true;
      gameLook = cycledOff = false;
      return;
    }
    takeOver(own, game);
    if (own.mode >= MODE_WARM) { lit = false; cycledOff = true; }
    else own.mode++;
  }
  // two presses: next colour or animation
  void variant(Look &own, const Look &game) {
    if (!lit) return;
    takeOver(own, game);
    if (own.mode == MODE_SOLID) own.solid = (own.solid + 1) % SOLID_COUNT;
    else if (own.mode == MODE_ANIM) own.anim = (own.anim + 1) % ANIM_COUNT;
  }
  // chosen on the page; -1 = not changed
  void pick(Look &own, const Look &game, bool timer, int mode, int solid, int anim) {
    if (mode == MODE_OFF && timer) { lit = gameLook = cycledOff = false; return; }
    takeOver(own, game);
    if (mode >= 0) own.mode = mode;
    if (solid >= 0) own.solid = solid;
    if (anim >= 0) own.anim = anim;
    lit = true;
    cycledOff = false;
  }
  void timerEdge(bool on, bool gameDays) { lit = on; gameLook = on && gameDays; cycledOff = false; }
  void timerModeChanged(Look &own, bool wasTimer, bool isTimer) {
    if (wasTimer && !isTimer) {
      if (!lit) own.mode = MODE_OFF;
      lit = true;
      gameLook = cycledOff = false;
    } else if (!wasTimer && isTimer && own.mode == MODE_OFF) {
      own.mode = MODE_ANIM;  // otherwise the timer would have nothing to switch on
    }
  }

 private:
  void takeOver(Look &own, const Look &game) { if (gameLook) { own = game; gameLook = false; } }
};
