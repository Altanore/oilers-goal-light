#pragma once
// All LED animations. Pure maths: time in, colours out. No hardware code.
#include <math.h>
#include <stdint.h>

struct Rgb { float r = 0, g = 0, b = 0; };  // 0..1, before brightness

static const Rgb C_ORANGE{1.0f, 0.24f, 0.0f};
static const Rgb C_BLUE{0.0f, 0.10f, 1.0f};
static const Rgb C_WHITE{1.0f, 0.80f, 0.62f};
static const Rgb C_WARM{1.0f, 0.48f, 0.13f};
static const Rgb C_RED{1.0f, 0.0f, 0.0f};

inline Rgb mul(Rgb c, float k) { return {c.r * k, c.g * k, c.b * k}; }
inline Rgb mix(Rgb a, Rgb b, float k) {
  return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k};
}
inline float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
inline float wrap1(float x) { return x - floorf(x); }
inline float ringDist(float a, float b) { float d = fabsf(wrap1(a - b)); return d > 0.5f ? 1 - d : d; }
inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; return x ^ (x >> 16); }
inline Rgb triColor(int i) { i = ((i % 3) + 3) % 3; return i == 0 ? C_ORANGE : i == 1 ? C_BLUE : C_WHITE; }

// ---- everyday looks ----
enum : uint8_t { MODE_SOLID = 0, MODE_ANIM = 1, MODE_WARM = 2, MODE_OFF = 3, MODE_COUNT = 4 };
static constexpr int SOLID_COUNT = 4;  // orange, blue, white, orange + blue
static constexpr int ANIM_COUNT = 7;   // spin, breathe, comet, sparkle, wave, duel, shuffle

inline void renderSolid(int idx, Rgb *o, int n) {
  for (int i = 0; i < n; i++)
    o[i] = idx == 0 ? C_ORANGE : idx == 1 ? C_BLUE : idx == 2 ? C_WHITE : (i < n / 2 ? C_ORANGE : C_BLUE);
}

inline void renderAnim(int idx, uint32_t ms, Rgb *o, int n, float speed = 1.0f) {
  const float t = ms / 1000.0f * speed;
  if (idx == 6) {  // shuffle: a different one every 20 s, never the same twice in a row
    idx = (int)((ms / 20000) * 5 % 6);
  }
  for (int i = 0; i < n; i++) {
    const float x = (float)i / n;
    switch (idx) {
      case 0: {  // spin: three blended colour blocks rotating
        const float p = wrap1(x - t * 0.15f) * 3;
        const int k = (int)p;
        o[i] = mix(triColor(k), triColor(k + 1), clamp01((p - k - 0.75f) * 4));
        break;
      }
      case 1: {  // breathe between orange and blue
        const float ph = wrap1(t / 8) * 2;
        o[i] = mul(ph < 1 ? C_ORANGE : C_BLUE, 0.12f + 0.88f * powf(sinf((ph < 1 ? ph : ph - 1) * (float)M_PI), 2));
        break;
      }
      case 2: {  // orange comet over deep blue
        const float tail = wrap1(t * 0.35f - x);
        o[i] = mix(mul(C_BLUE, 0.25f), C_ORANGE, powf(1 - tail, 6));
        break;
      }
      case 3: {  // sparkles in all three colours
        o[i] = mul(C_BLUE, 0.18f);
        const float q = t * 1.3f + (hash32(i) % 1000) / 1000.0f;
        const uint32_t slot = (uint32_t)q, h = hash32(i * 977 + slot * 131);
        if (h % 100 < 55) o[i] = mix(o[i], triColor(h >> 8), powf(sinf((q - slot) * (float)M_PI), 2));
        break;
      }
      case 4:  // wave
        o[i] = mix(C_BLUE, C_ORANGE, 0.5f + 0.5f * sinf((x * 2 - t * 0.3f) * 2 * (float)M_PI));
        break;
      default: {  // duel: orange and blue circling in opposite directions, white where they meet
        const float a = clamp01(1 - ringDist(x, t * 0.25f) * 6), b = clamp01(1 - ringDist(x, -t * 0.25f + 0.5f) * 6);
        Rgb c = {C_ORANGE.r * a + C_BLUE.r * b, C_ORANGE.g * a + C_BLUE.g * b, C_ORANGE.b * a + C_BLUE.b * b};
        o[i] = mix(c, C_WHITE, clamp01(a * b * 2));
      }
    }
  }
}

// ---- goal: red flashes -> red beacon -> orange, blue and white -> slow fade ----
static constexpr uint32_t GOAL_FLASH_MS = 4080, GOAL_BEACON_MS = 6000, GOAL_SOLID_MS = 5000, GOAL_FADE_MS = 4000;
static constexpr uint32_t GOAL_MS = GOAL_FLASH_MS + GOAL_BEACON_MS + GOAL_SOLID_MS + GOAL_FADE_MS;
static constexpr uint32_t FLASH_PERIOD_MS = 340;  // just under 3 flashes a second. Don't go faster (seizure safety).

inline void renderGoal(uint32_t ms, Rgb *o, int n) {
  if (ms < GOAL_FLASH_MS) {
    const float k = (ms % FLASH_PERIOD_MS) < FLASH_PERIOD_MS / 2 ? 1.0f : 0.0f;
    for (int i = 0; i < n; i++) o[i] = mul(C_RED, k);
    return;
  }
  ms -= GOAL_FLASH_MS;
  if (ms < GOAL_BEACON_MS) {
    const float head = ms / 1000.0f;  // one turn a second
    for (int i = 0; i < n; i++) {
      const float d = ringDist((float)i / n, head);
      o[i] = mul(C_RED, 0.04f + 0.96f * powf(clamp01(1 - d * 3.2f), 1.6f));
    }
    return;
  }
  ms -= GOAL_BEACON_MS;
  float k = clamp01(ms / 400.0f);
  if (ms > GOAL_SOLID_MS) { k = 1 - clamp01((ms - GOAL_SOLID_MS) / (float)GOAL_FADE_MS); k *= k; }
  for (int i = 0; i < n; i++) o[i] = mul(triColor(i * 3 / n), k);
}

// ---- win: a random animation every 8 s, sped up. seed makes every party different ----
inline void renderWin(uint32_t ms, uint32_t seed, Rgb *o, int n) {
  const uint32_t slot = ms / 8000, into = ms % 8000;
  int idx = hash32(seed + slot) % 6;
  if (slot && idx == (int)(hash32(seed + slot - 1) % 6)) idx = (idx + 1) % 6;
  renderAnim(idx, into + (hash32(seed) % 5000), o, n, idx == 1 ? 3.0f : 2.2f);
  const float k = into < 400 ? into / 400.0f : into > 7600 ? (8000 - into) / 400.0f : 1.0f;
  for (int i = 0; i < n; i++) o[i] = mul(o[i], k);
}

// ---- shootout: a white "puck" sliding back and forth between an orange and a blue end ----
inline void renderShootout(uint32_t ms, Rgb *o, int n) {
  const float t = ms / 1000.0f;
  const float pulse = 0.22f + 0.13f * sinf(t * 2 * (float)M_PI * 0.8f);  // slow heartbeat
  const float pos = 0.5f - 0.5f * cosf(t * 2 * (float)M_PI / 2.6f);
  for (int i = 0; i < n; i++) {
    const float x = (float)i / n, side = x < 0.5f ? x * 2 : (1 - x) * 2;  // both halves mirror each other
    o[i] = mix(mul(mix(C_BLUE, C_ORANGE, side), pulse), C_WHITE, powf(clamp01(1 - fabsf(side - pos) * 4), 2));
  }
}

// ---- button feedback ----
inline void renderFill(float k, Rgb c, Rgb *o, int n) {  // k = 0..1 of the ring lit
  for (int i = 0; i < n; i++) o[i] = mul(c, clamp01(k * n - i));
}
inline void renderSetup(uint32_t ms, Rgb *o, int n) {  // waiting for Wi-Fi setup: two calm blue dots
  for (int i = 0; i < n; i++) {
    const float x = (float)i / n, p = ms / 4000.0f;
    const float d = fminf(ringDist(x, p), ringDist(x, p + 0.5f));
    o[i] = mul(C_BLUE, 0.05f + 0.6f * powf(clamp01(1 - d * 7), 2));
  }
}

// Colours -> 8-bit GRB data with brightness and a current limit. Returns estimated milliamps.
inline float packGrb(const Rgb *in, int n, float brightness, float maxMa, uint8_t *out) {
  float sum = 0;
  for (int i = 0; i < n; i++) sum += clamp01(in[i].r) + clamp01(in[i].g) + clamp01(in[i].b);
  const float b2 = brightness * brightness;  // looks linear to the eye
  float ma = sum * b2 * 20.0f + n;           // ~20 mA per colour, ~1 mA idle
  float k = b2;
  if (ma > maxMa) { k *= (maxMa - n) / (ma - n); ma = maxMa; }
  for (int i = 0; i < n; i++) {
    out[i * 3 + 0] = (uint8_t)(clamp01(in[i].g) * k * 255 + 0.5f);
    out[i * 3 + 1] = (uint8_t)(clamp01(in[i].r) * k * 255 + 0.5f);
    out[i * 3 + 2] = (uint8_t)(clamp01(in[i].b) * k * 255 + 0.5f);
  }
  return ma;
}
