// Runs on a computer: g++ -std=c++17 -I <ArduinoJson>/src test/test.cpp -o /tmp/t && /tmp/t
#include <cstdio>
#include <cstdlib>
#include "../src/button.h"
#include "../src/effects.h"
#include "../src/game_tracker.h"
#include "../src/nhl_parse.h"
#include "../src/peers.h"
#include "../src/ring.h"
#include "../src/schedule.h"
static int fails = 0, count = 0;
#define CHECK(x) do { count++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

struct Feed {
  GameTracker t; uint32_t ms = 1000;
  uint8_t go(const char *st, int us, int them, bool so = false, uint32_t dt = 10000) {
    ms += dt; Sample s; s.phase = phaseFromState(st); s.us = us; s.them = them; s.shootout = so;
    return t.onSample(1, s, ms);
  }
};

void tracker() {
  { Feed f; CHECK(f.go("PRE", 0, 0) == 0); CHECK(f.go("LIVE", 0, 0) == 0); CHECK(f.go("LIVE", 1, 0) == EV_GOAL);
    CHECK(f.go("LIVE", 1, 0) == 0); CHECK(f.go("LIVE", 1, 1) == 0); CHECK(f.go("CRIT", 3, 1) == EV_GOAL);
    CHECK(f.go("OVER", 3, 1) == EV_WIN); CHECK(f.go("FINAL", 3, 1) == 0); CHECK(f.go("OFF", 3, 1) == 0); }
  { Feed f; f.go("PRE", 0, 0); CHECK(f.go("LIVE", 1, 0) == EV_GOAL); }             // goal before first live answer
  { Feed f; CHECK(f.go("LIVE", 4, 2) == 0); CHECK(f.go("LIVE", 5, 2) == EV_GOAL); } // switched on mid-game
  { Feed f; CHECK(f.go("FINAL", 4, 2) == 0); CHECK(f.t.finished); }                 // switched on after the game
  { Feed f; f.go("LIVE", 2, 2); CHECK(f.go("OVER", 3, 2) == (EV_GOAL | EV_WIN)); }  // overtime winner
  { Feed f; f.go("LIVE", 2, 2); CHECK(f.go("OVER", 2, 3) == EV_LOSS); }
  { Feed f; f.go("LIVE", 2, 1); CHECK(f.go("LIVE", 3, 1) == EV_GOAL);               // flickering feed: only one party
    CHECK(f.go("LIVE", 2, 1) == 0); CHECK(f.go("LIVE", 3, 1) == 0); CHECK(f.go("LIVE", 2, 1) == 0); CHECK(f.go("LIVE", 3, 1) == 0); }
  { Feed f; f.go("LIVE", 0, 0); f.go("LIVE", 1, 0); f.go("LIVE", 0, 0); f.go("LIVE", 0, 0); f.go("LIVE", 0, 0);
    CHECK(f.go("LIVE", 1, 0) == EV_GOAL); }                                         // called back, then a real one
  { Feed f; f.go("LIVE", 2, 2); CHECK(!f.t.inShootout(f.ms)); CHECK(f.go("LIVE", 2, 2, true) == 0); CHECK(f.t.inShootout(f.ms));
    CHECK(!f.t.inShootout(f.ms + 200000)); f.go("LIVE", 2, 2, true);
    CHECK(f.go("OVER", 2, 2, true) == 0); CHECK(f.t.inShootout(f.ms));              // result not posted yet
    CHECK(f.go("OVER", 3, 2, true) == EV_WIN); CHECK(!f.t.inShootout(f.ms)); }      // no goal effect, just the win
  { Feed f; f.go("LIVE", 2, 2, true); CHECK(f.go("FINAL", 2, 3, true) == EV_LOSS); }
  { Feed f; f.go("LIVE", 1, 0); CHECK(f.go("LIVE", 3, 0, false, 600000) == 0); CHECK(f.go("LIVE", 4, 0) == EV_GOAL); } // outage
  { Feed f; f.go("LIVE", 1, 0); CHECK(f.go("OFF", 3, 0, false, 3600000) == 0); CHECK(f.t.finished); }
  { Feed f; f.go("LIVE", 1, 0); CHECK(f.go("WEIRD", 9, 0) == 0); CHECK(f.go(nullptr, 9, 0) == 0); CHECK(f.go("LIVE", 1, 0) == 0); }
  { Feed f; f.go("LIVE", 1, 0); f.t.reset(0); CHECK(f.go("LIVE", 2, 0) == 0); }
  Sample live; live.phase = Phase::Live;
  CHECK(pollSeconds(live, -100, 0) == 10); live.intermission = true; CHECK(pollSeconds(live, -100, 0) == 30);
  CHECK(pollSeconds(Sample(), 500, 0) == 60); CHECK(pollSeconds(live, 0, 9) == 60);
}

void clocks() {
  CHECK(parseUtc("2026-12-27T23:00:00Z") == 1798412400); CHECK(parseUtc("1970-01-01T00:00:00Z") == 0);
  CHECK(parseUtc("2028-02-29T12:00:00Z") == 1835438400); CHECK(parseUtc("junk") == 0); CHECK(parseUtc(nullptr) == 0);
  CHECK(inWindow(600, 540, 660)); CHECK(!inWindow(660, 540, 660)); CHECK(inWindow(30, 1380, 60)); CHECK(!inWindow(720, 1380, 60)); CHECK(!inWindow(5, 5, 5));
  CHECK(lampShouldBeOn(LAMP_DAILY, 1100, 1020, 1380, false, false)); CHECK(!lampShouldBeOn(LAMP_MANUAL, 1100, 1020, 1380, true, true));
  CHECK(lampShouldBeOn(LAMP_GAMEDAYS, 1100, 1020, 1380, true, false)); CHECK(!lampShouldBeOn(LAMP_GAMEDAYS, 1100, 1020, 1380, false, true));
  CHECK(lampShouldBeOn(LAMP_GAMEDAYS, 20, 1020, 60, false, true)); CHECK(!lampShouldBeOn(LAMP_GAMEDAYS, 20, 1020, 60, true, false));
  CHECK(versionNewer("1.0.10", "1.0.9")); CHECK(!versionNewer("1.0.0", "1.0.0")); CHECK(versionNewer("2.0.0", "1.9.9")); CHECK(!versionNewer("x", "1.0.0")); CHECK(!versionNewer("0.9.9", "1.0.0"));
}

struct Press { Button b; uint32_t t = 0; int seen[6] = {0};
  void run(bool d, uint32_t ms) { for (uint32_t e = t + ms; t < e; t += 10) seen[b.update(d, t)]++; } };
void buttons() {
  { Press p; p.run(0, 100); p.run(1, 80); p.run(0, 600); CHECK(p.seen[Button::Click1] == 1); }
  { Press p; p.run(1, 80); p.run(0, 120); p.run(1, 80); p.run(0, 600); CHECK(p.seen[Button::Click2] == 1 && !p.seen[Button::Click1]); }
  { Press p; for (int i = 0; i < 3; i++) { p.run(1, 80); p.run(0, 120); } p.run(0, 600); CHECK(p.seen[Button::Click3] == 1 && !p.seen[Button::Click1]); }
  { Press p; p.run(1, 10); p.run(0, 600); CHECK(!p.seen[Button::Click1]); }                       // contact bounce
  { Press p; p.run(1, 2500); p.run(0, 600); CHECK(p.seen[Button::HoldRelease] == 1 && !p.seen[Button::Click1]); }
  { Press p; p.run(1, 6000); p.run(0, 600); CHECK(!p.seen[Button::HoldRelease] && !p.seen[Button::LongHold]); }
  { Press p; p.run(1, 12000); p.run(0, 600); CHECK(p.seen[Button::LongHold] == 1 && !p.seen[Button::HoldRelease] && !p.seen[Button::Click1]); }
}

void effects() {
  const int N = 20; Rgb o[N]; uint8_t px[N * 3];
  auto ok = [&] { for (auto &c : o) if (!(c.r >= -0.001 && c.g >= -0.001 && c.b >= -0.001 && c.r < 2.1 && c.g < 2.1 && c.b < 2.1)) return false; return true; };
  bool good = true;
  for (uint32_t t = 0; t < 200000; t += 37) {
    for (int a = 0; a < ANIM_COUNT; a++) { renderAnim(a, t, o, N); good &= ok(); }
    renderWin(t, 12345, o, N); good &= ok(); renderShootout(t, o, N); good &= ok(); renderSetup(t, o, N); good &= ok();
  }
  renderAnim(3, 4000000000u, o, N); good &= ok();
  CHECK(good);
  for (uint32_t t = 0; t < GOAL_MS; t += 5) { renderGoal(t, o, N); good &= ok(); } CHECK(good);
  // Seizure safety: count whole-ring flashes in every 1 s window, all effects
  auto worst = [&](auto draw, uint32_t len) {
    int w = 0; static uint32_t ups[200000]; int k = 0; bool hi = false;
    for (uint32_t t = 0; t < len; t += 5) { draw(t); float s = 0; for (auto &c : o) s += c.r * .3f + c.g * .6f + c.b * .1f + c.r * .2f; s /= N;
      if (!hi && s > 0.18f) { hi = true; ups[k++] = t; } else if (hi && s < 0.06f) hi = false; }
    for (int i = 0; i < k; i++) { int j = i; while (j < k && ups[j] < ups[i] + 1000) j++; if (j - i > w) w = j - i; } return w; };
  int g = worst([&](uint32_t t) { renderGoal(t, o, N); }, GOAL_MS);
  int wn = worst([&](uint32_t t) { renderWin(t, 99, o, N); }, 200000), so = worst([&](uint32_t t) { renderShootout(t, o, N); }, 60000);
  printf("max whole-ring flashes per second: goal %d, win %d, shootout %d\n", g, wn, so); CHECK(g <= 3 && wn <= 3 && so <= 3);
  renderGoal(GOAL_MS - 1, o, N); CHECK(o[0].r < 0.01f);
  for (auto &c : o) c = {1, 1, 1};
  CHECK(packGrb(o, N, 1.0f, 900, px) <= 900.1f); int sum = 0; for (auto v : px) sum += v; CHECK(sum / 255.0 * 20 + N <= 905);
  for (auto &c : o) { c = {1, 0, 0}; }
  packGrb(o, N, 1.0f, 900, px); CHECK(px[0] == 0 && px[1] == 255 && px[2] == 0);  // GRB order
}
void parsing() {
  Game g[10];
  const char *sch = R"({"previousSeason":1,"clubTimezone":"America/Edmonton","games":[
   {"id":2026020583,"gameDate":"2026-12-20","venue":{"default":"Rogers Place"},"startTimeUTC":"2026-12-21T00:00:00Z","gameState":"OFF","gameScheduleState":"OK","tvBroadcasts":[{"id":1}],"awayTeam":{"id":24,"abbrev":"ANA","score":2},"homeTeam":{"abbrev":"EDM","score":3}},
   {"id":2026020613,"startTimeUTC":"2026-12-27T23:00:00Z","gameState":"FUT","gameScheduleState":"OK","awayTeam":{"abbrev":"EDM"},"homeTeam":{"abbrev":"CBJ"}},
   {"id":2026020622,"startTimeUTC":"2026-12-29T00:00:00Z","gameState":"FUT","gameScheduleState":"PPD","awayTeam":{"abbrev":"EDM"},"homeTeam":{"abbrev":"WSH"}}]})";
  CHECK(parseSchedule(sch, strlen(sch), "EDM", g, 10) == 3);
  CHECK(g[0].id == 2026020583 && g[0].home && g[0].done && !strcmp(g[0].opp, "ANA"));
  CHECK(!g[1].home && !g[1].done && !g[1].off && !strcmp(g[1].opp, "CBJ") && g[1].start == 1798412400); CHECK(g[2].off);
  CHECK(parseSchedule("{}", 2, "EDM", g, 10) == -1); CHECK(parseSchedule("<html>", 6, "EDM", g, 10) == -1);
  CHECK(parseSchedule("{\"games\":[]}", 12, "EDM", g, 10) == 0); CHECK(parseSchedule("{\"games\":[{\"x\":1}]}", 19, "EDM", g, 10) == -1);
  CHECK(parseSchedule(sch, strlen(sch) / 2, "EDM", g, 10) == -1);  // cut-off download
  auto box = [](const char *st, const char *type, const char *scores) {
    static char b[600]; snprintf(b, sizeof b, R"({"id":1,"gameState":"%s","periodDescriptor":{"number":5,"periodType":"%s"},"awayTeam":{"abbrev":"ANA"%s},"homeTeam":{"abbrev":"EDM"%s},"clock":{"timeRemaining":"00:00","inIntermission":true},"playerByGameStats":{"awayTeam":{"forwards":[{"x":[1,2]}]}}})", st, type, scores, scores); return b; };
  Sample s; const char *b = box("LIVE", "SO", ",\"score\":2");
  CHECK(parseBoxscore(b, strlen(b), "EDM", s) && s.phase == Phase::Live && s.shootout && s.us == 2 && s.them == 2 && s.period == 5 && s.intermission);
  b = box("PRE", "REG", ""); CHECK(parseBoxscore(b, strlen(b), "EDM", s) && s.phase == Phase::Pre);
  b = box("LIVE", "REG", ""); CHECK(!parseBoxscore(b, strlen(b), "EDM", s));     // score went missing = format changed
  b = box("NEW", "REG", ",\"score\":2"); CHECK(!parseBoxscore(b, strlen(b), "EDM", s));
  b = box("LIVE", "REG", ",\"score\":2"); CHECK(!parseBoxscore(b, strlen(b), "TOR", s));
}
void ring() {
  { Ring r; Look own, game; int seen[4] = {0}; for (int i = 0; i < 4; i++) { r.next(own, game, false); seen[r.shown(own, game).mode]++; }
    for (int s : seen) CHECK(s == 1); }                                              // no timer: works as before
  { Ring r; Look own{MODE_SOLID, 1, 0}, game{MODE_ANIM, 0, 4}; r.timerEdge(false, true); CHECK(r.shown(own, game).mode == MODE_OFF);
    r.timerEdge(true, true); Look k = r.shown(own, game); CHECK(k.mode == MODE_ANIM && k.anim == 4);       // game day look
    r.timerEdge(false, true); CHECK(own.mode == MODE_SOLID && own.solid == 1);                             // everyday look untouched
    r.timerEdge(true, false); k = r.shown(own, game); CHECK(k.mode == MODE_SOLID && k.solid == 1); }       // daily uses it
  { Ring r; Look own{MODE_ANIM, 0, 2}, game; r.timerEdge(false, false); r.next(own, game, true);           // press while off = back on
    CHECK(r.shown(own, game).mode == MODE_ANIM && own.anim == 2);
    int seen[4] = {0}; for (int i = 0; i < 8; i++) { r.next(own, game, true); seen[r.shown(own, game).mode]++; } for (int s : seen) CHECK(s == 2); }
  { Ring r; Look own{MODE_WARM, 0, 0}, game; r.pick(own, game, true, MODE_OFF, -1, -1); CHECK(!r.lit && own.mode == MODE_WARM); // off tonight, not forever
    r.timerEdge(true, false); CHECK(r.shown(own, game).mode == MODE_WARM); }
  { Ring r; Look own, game{MODE_SOLID, 3, 0}; r.timerEdge(true, true); r.variant(own, game); CHECK(!r.gameLook && own.mode == MODE_SOLID && own.solid == 0 && game.solid == 3); }
  { Ring r; Look own{MODE_OFF, 0, 0}; r.timerModeChanged(own, false, true); CHECK(own.mode == MODE_ANIM);
    r.timerEdge(false, false); r.timerModeChanged(own, true, false); CHECK(own.mode == MODE_OFF && r.lit); }
}
void delays() {
  RevealQueue q; Reveal r, o; r.at = 1000; r.ev = EV_GOAL; q.push(r); r.at = 11000; r.ev = EV_WIN; q.push(r);
  CHECK(!q.pop(20000, 25000, o)); CHECK(q.pop(26000, 25000, o) && o.ev == EV_GOAL); CHECK(!q.pop(26000, 25000, o)); CHECK(q.pop(36000, 25000, o) && o.ev == EV_WIN && q.empty());
  r.at = 5; q.push(r); CHECK(q.pop(5, 0, o));                                          // no delay = at once
  r.at = 0xFFFFFF00u; q.push(r); CHECK(!q.pop(100, 1000, o)); CHECK(q.pop(1000, 1000, o)); // clock counter wraps after 49 days
  int goals = 0; for (int i = 0; i < 40; i++) { r.at = 0; r.ev = i == 0 ? EV_GOAL : 0; q.push(r); } while (q.pop(9, 0, o)) goals += o.ev & EV_GOAL; CHECK(goals == 1);
}
void names() {
  char o[32]; auto host = [&](const char *n) { hostFromName(n, o); return o; };
  CHECK(!strcmp(host(""), "oilers-lamp")); CHECK(!strcmp(host("Basement"), "oilers-basement")); CHECK(!strcmp(host("Mom & Dad's room!"), "oilers-mom-dads-room"));
  CHECK(!strcmp(host("  ***  "), "oilers-lamp")); CHECK(!strcmp(host("Caf\xC3\xA9"), "oilers-caf")); CHECK(strlen(host("ABCDEFGHIJKLMNOPQRSTUVWXYZ")) == 31);
  char c[NAME_MAX_BYTES + 1]; cleanName("  Den\n ", c); CHECK(!strcmp(c, "Den"));
  cleanName("abcdefghijklmnopqrstuvw\xC3\xA9zz", c); CHECK(!strcmp(c, "abcdefghijklmnopqrstuvw"));  // é would be cut in half
  cleanName("abcdefghijklmnopqrstuv\xC3\xA9zz", c); CHECK(strlen(c) == 24);
}
void peers() {
  PeerMsg m, r; m.type = 1; m.from = 7; strcpy(m.name, "Den"); strcpy(m.host, "oilers-den"); Sample s; s.phase = Phase::Live; s.us = 3; s.them = 2; s.period = 5; s.shootout = true;
  m.setScore(2026020613, s); uint8_t b[300] = {0}; memcpy(b, &m, sizeof m);
  CHECK(readPeer(b, sizeof m, 9, r) && r.game == 2026020613 && r.score().us == 3 && r.score().shootout && !r.score().intermission && r.score().phase == Phase::Live);
  CHECK(readPeer(b, sizeof m + 20, 9, r)); CHECK(!readPeer(b, sizeof m, 7, r)); CHECK(!readPeer(b, sizeof m - 1, 9, r));   // newer lamp ok; own echo and cut-off not
  strcpy(m.host, "oilers-<b>"); memcpy(b, &m, sizeof m); CHECK(!readPeer(b, sizeof m, 9, r)); b[0] = 'X'; CHECK(!readPeer(b, sizeof m, 9, r));
  // two lamps hearing each other's answers, one of them a bit behind: exactly one goal each
  GameTracker a, c; int ga = 0, gc = 0; uint32_t t = 1000; Sample x; x.phase = Phase::Live;
  for (int i = 0; i < 40; i++, t += 5000) { x.us = (i % 2 ? i >= 10 : i >= 15); for (int k = 0; k < 2; k++) { ga += a.onSample(1, x, t + k) & EV_GOAL; gc += c.onSample(1, x, t + k) & EV_GOAL; } }
  CHECK(ga == 1 && gc == 1);
}
int main() { names(); peers(); ring(); delays(); parsing(); tracker(); clocks(); buttons(); effects(); printf("%d checks, %d failed\n", count, fails); return fails != 0; }
