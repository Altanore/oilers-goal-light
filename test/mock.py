"""Pretend lamp for trying the web page on a computer: python3 test/mock.py [normal|live|error|setup]"""
import http.server, json, sys, time
mode = sys.argv[1] if len(sys.argv) > 1 else "normal"
n = int(time.time())
S = dict(fw="1.0.0", now=n, minutes=1065, uptime=500, setup=mode == "setup", lamp=True, name="Basement", host="oilers-basement", ap="Oilers-Lamp-Setup", peers=[dict(name="Den", host="oilers-den", ip="192.168.1.51"), dict(name="", host="oilers-lamp", ip="192.168.1.52")], show=0, gameLookOn=True,
  wifi=dict(ssid="" if mode == "setup" else "HomeWiFi", ip="192.168.1.50", rssi=-55, online=mode != "setup", result=0),
  game=dict(active=0, schedule=True),
  next=[dict(id=1, opp="CBJ", home=False, start=n + 9000, off=False, skip=False), dict(id=2, opp="WSH", home=False, start=n + 100000, off=False, skip=True), dict(id=3, opp="BOS", home=True, start=n + 300000, off=True, skip=False)],
  cfg=dict(goalFx=True, shootoutFx=True, mode=1, solid=0, anim=0, bright=50, goalBright=90, winSecs=120, lampMode=2, lampOn=1020, lampOff=1380, quiet=False, quietFrom=1380, quietTo=420, autoUpdate=True, okLight=True, goalDelay=20, stripMode=2, stripOn=1020, stripOff=1380, gdMode=1, gdSolid=0, gdAnim=5, tz="x", tzName="America/Edmonton"),
  errors=[], update=dict(version="", status="Up to date", busy=False, progress=0))
if mode == "live": S["game"] = dict(active=1, schedule=True, phase="live", us=3, them=2, period=2, so=False, age=5); S["game"]["int"] = False
if mode == "error": S["errors"] = [dict(code=3, title="NHL scores aren't answering", help="This is usually a short outage at the NHL's end. The lamp keeps trying and recovers by itself.", since=n)]
class H(http.server.BaseHTTPRequestHandler):
  def log_message(self, *a): pass
  def out(self, o, t="application/json"):
    b = o if isinstance(o, bytes) else json.dumps(o).encode(); self.send_response(200); self.send_header("Content-Type", t); self.end_headers(); self.wfile.write(b)
  def do_GET(self):
    p = self.path
    if p == "/": self.out(open("web/index.html", "rb").read(), "text/html")
    elif p == "/api/log": self.out([dict(at=n, text="Schedule loaded: 84 games"), dict(at=0, text="Oilers goal light 1.0.0 started")])
    elif p == "/api/scan": self.out(dict(list=[dict(ssid="HomeWiFi", rssi=-50, open=False), dict(ssid="Neighbour <5G>", rssi=-80, open=False)]))
    else: self.out(S)
  def do_POST(self):
    b = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
    if self.path == "/api/set":
      d = json.loads(b); print("SET", d, flush=True)
      if "name" in d: S["name"] = d.pop("name"); S["host"] = "oilers-" + (S["name"].lower() or "lamp")
      if "lamp" in d: S["lamp"] = d.pop("lamp")
      if "skipId" in d:
        for g in S["next"]:
          if g["id"] == d["skipId"]: g["skip"] = d["skip"]
      S["cfg"].update({k: v for k, v in d.items() if k in S["cfg"]})
    if self.path == "/api/do": print("DO", b, flush=True); S["show"] = dict(goal=1, win=2, shootout=3).get(b, 0)
    if self.path == "/api/wifi": print("WIFI", b, flush=True); S["wifi"]["result"] = 2 if "good" in b else 3
    self.out(S)
http.server.ThreadingHTTPServer(("", int(sys.argv[2]) if len(sys.argv) > 2 else 8000), H).serve_forever()
