#!/usr/bin/env python3
"""Tests the page "Repeater" against the real repeater firmware: python3 repeaters.py BUILD_DIRECTORY

Hub --- simulated LoRa --- Hochwald --- network --- Talblick --- network --- Steinkopf
"""
import http.client, json, os, shutil, subprocess, sys, tempfile, time

B = os.path.abspath(sys.argv[1])
tmp = tempfile.mkdtemp()
procs = []
PORT, LAN = 18121, 48121


def run(name, *a):
    p = subprocess.Popen([os.path.join(B, name), *a], stdout=subprocess.PIPE if name == "repeater-sim" else subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
    procs.append(p)
    return p


def repeater(name, lan, peers, *do, **kw):
    a = ["--lan", str(lan)] + [x for p in peers for x in ("--peer", f"127.0.0.1:{p}")] + [x for c in (f"set name {name}", "set txdelay 0.1") + do for x in ("--do", c)]
    for k, v in kw.items(): a += ["--" + k] + ([str(v)] if v is not True else [])
    p = run("repeater-sim", *a)
    p.key = p.stdout.readline().strip().lower()
    return p


def req(method, path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=20)
    c.request(method, path, json.dumps(body) if body is not None else None, {"Content-Type": "application/json"})
    r = c.getresponse()
    return r.status, json.loads(r.read())


def post(path, ok=True, **body):
    s, j = req("POST", path, body)
    assert (s == 200) == ok, (path, s, j)
    return j


def until(f, what, t=60):
    end = time.time() + t
    while time.time() < end:
        r = f()
        if r: print("ok  ", what, flush=True); return r
        time.sleep(.2)
    print(json.dumps(req("GET", "/api/repeaters")[1], indent=1, ensure_ascii=False))
    raise SystemExit("FAILED: " + what)


def check(c, what):
    if not c:
        print(json.dumps(req("GET", "/api/repeaters")[1], indent=1, ensure_ascii=False))
        raise SystemExit("FAILED: " + what)
    print("ok  ", what, flush=True)


def up():
    try: return req("GET", "/api/updates?since=0")[1]
    except OSError: return None


def start():
    h = run("meshcore-hub", "--no-browser", "--port", str(PORT), "--data", os.path.join(tmp, "hub"))
    until(up, "hub starts")
    return h


def get(p): return next((x for x in req("GET", "/api/repeaters")[1]["repeaters"] if x["conv"] == "c:" + p.key), None)
def name(p): return next((c["name"] for c in up()["meta"]["contacts"] if c["conv"] == "c:" + p.key), None)
def query(p, **kw):
    post("/api/repeaters/query", convs=["c:" + p.key], **kw)
    return until(lambda: (lambda x: x if x["state"] in ("ok", "error") else None)(get(p)), "query of " + (name(p) or "?") + " ends", 150)


try:
    run("kiss-sim", tmp + "/ma", tmp + "/mb"); time.sleep(1)
    hub = start()
    post("/api/settings", name="Zentrale", lan={"enabled": False}, lora={"enabled": True, "port": tmp + "/ma"})
    until(lambda: any(l["up"] for l in up()["links"]), "modem connected")
    check(req("GET", "/api/repeaters")[1]["repeaters"] == [], "no repeaters yet")
    r1 = repeater("Hochwald", LAN + 1, [LAN + 2], "set guest.password gast", "set owner.info Verein|Tel. 123", "set tx 20", "set lat 50.5", kiss=tmp + "/mb", snr=-3.5)
    r2 = repeater("Talblick", LAN + 2, [LAN + 1, LAN + 3], snr=7.25)
    r3 = repeater("Steinkopf", LAN + 3, [LAN + 2], "set guest.password gast", "set repeat off", snr=1.5)
    until(lambda: all(get(r) for r in (r1, r2, r3)), "all repeaters are listed")

    # passive: signal of the one in direct reach, sign of life of all
    check(get(r1)["rx"]["snr"] == 6.25 and get(r1)["rx"]["rssi"] == -87 and get(r1)["rx"]["link"] == "LoRa", "direct signal")
    check("rx" not in get(r2) and all(get(r)["seen"] > time.time() - 60 for r in (r1, r2, r3)), "others have no signal of their own")

    # search finds a neighbour that never announced itself
    post("/api/contacts/remove", conv="c:" + r1.key)
    check(get(r1) is None, "removed")
    post("/api/repeaters/search")
    until(lambda: get(r1), "search finds the neighbour again")
    check(name(r1) == "Repeater " + r1.key[:8] and get(r1)["tx"]["snr"] == 6.25, "it has no name yet, but tells how it receives us")
    check(req("GET", "/api/repeaters")[1]["search"]["found"] == 1, "only direct neighbours answer")

    # without password, guest login not allowed
    x = query(r1)
    c = x["config"]
    check(x["state"] == "ok" and name(r1) == "Hochwald", "query brings the name")
    check(c["owner"] == "Verein\nTel. 123" and c["forwards"] is True and abs(c["clock"]) < 5 and c["role"] == "none" and "settings" not in c, "public details")
    check(x["trace"]["snr"] == [6.25, 6.25] and x["trace"]["path"] == [r1.key], "trace there and back")

    # two hops away, guests allowed
    x = query(r2)
    c = x["config"]
    check(c["role"] == "guest" and c["version"].startswith("v1.") and c["status"]["battery_mv"] == 4012 and c["status"]["received"] >= c["status"]["received_flood"] > 0 and c["status"]["last_snr"] == 7.25 and "settings" not in c, "guest sees version and state")
    check(x["trace"]["path"] == [r1.key[:2], r2.key, r1.key[:2]] and x["trace"]["snr"] == [6.25, 7.25, -3.5, 6.25], "trace names the signal of each leg")

    # administrator
    x = query(r1, password="falsch")
    check(x["state"] == "error" and "Passwort" in x["error"], "wrong password is reported")
    x = query(r1, password="geheim")
    s = x["config"]["settings"]
    print("    ", s)
    check(x["config"]["role"] == "admin" and s["radio"].startswith("869.") and s["tx"] == "20" and s["repeat"] == "on" and s["lat"] == "50.5" and s["flood.advert.interval"] == "47" and x["config"]["board"] == "Simulated Repeater", "administrator sees the settings")
    check(not any("password" in k for k in s) and "geheim" not in json.dumps(req("GET", "/api/repeaters")[1]) and "gast" not in json.dumps(req("GET", "/api/repeaters")[1]), "no passwords among them")
    x = query(r1)
    check(x["config"]["role"] == "admin", "the repeater remembers us, no password needed again")
    x = query(r2, password="geheim")
    check(x["config"]["settings"]["repeat"] == "on" and x["config"]["role"] == "admin", "administrator over one repeater")
    x = query(r3, password="geheim")
    check(x["config"]["settings"]["repeat"] == "off" and x["config"]["forwards"] is False, "administrator over two repeaters")

    # no route known: a flooded login finds it
    post("/api/repeaters/stop")
    check(all("geheim" not in open(os.path.join(d, f), errors="replace").read() for d, _, fs in os.walk(os.path.join(tmp, "hub")) for f in fs), "no password is stored")

    # silence, and the queue
    r3.kill()
    post("/api/repeaters/query", convs=["c:" + r3.key, "c:" + r1.key])
    until(lambda: get(r3)["state"] == "run", "first one runs")
    check(get(r1)["state"] == "wait", "second one waits")
    until(lambda: get(r3)["state"] == "error" and get(r3)["error"].startswith("Keine Antwort"), "silence is reported", 150)
    check(get(r3)["config"]["settings"]["repeat"] == "off", "earlier answers stay")
    until(lambda: get(r1)["state"] == "run", "then the next one runs")
    post("/api/repeaters/stop")
    check(get(r1)["state"] == "" and req("GET", "/api/repeaters")[1]["queue"] == 0, "stopped")

    for bad in (dict(convs=[]), dict(convs=["c:00"]), dict(convs=["c:" + r1.key], password="x" * 16), dict(convs=["c:" + r1.key, "c:" + r2.key], password="x")):
        post("/api/repeaters/query", ok=False, **bad)
    before = get(r1)
    hub.terminate(); hub.wait(); time.sleep(1); hub = start()
    after = get(r1)
    check(after["config"] == before["config"] and after["trace"] == before["trace"] and after["seen"] >= before["seen"], "everything survives a restart")
    print("ALL PASSED")
finally:
    for p in procs: p.kill()
    shutil.rmtree(tmp, ignore_errors=True)
