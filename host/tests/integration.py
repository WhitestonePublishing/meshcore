#!/usr/bin/env python3
"""End-to-end test: python3 integration.py <meshcore-hub command> [--kiss PORT_A PORT_B] [--smtp CERT KEY]

Starts two nodes with fresh data directories and lets them talk to each other,
over the LAN link or over two KISS modems.
"""
import email, email.policy, http.client, http.server, json, os, shlex, shutil, subprocess, sys, tempfile, threading, time

import smtp_server

args = sys.argv[1:]
cert = None
if "--smtp" in args:      # certificate and key for "localhost", trusted by this system
    i = args.index("--smtp"); cert = args[i + 1:i + 3]; del args[i:i + 3]
kiss = None
if "--kiss" in args:
    i = args.index("--kiss"); kiss = args[i + 1:i + 3]; del args[i:i + 3]
CMD = shlex.split(args[0], posix=os.name != "nt")
WAIT = 40
hooks = []


class Hook(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        hooks.append((self.path, self.headers["Content-Type"], self.rfile.read(int(self.headers["Content-Length"])).decode()))
        self.send_response(200); self.send_header("Content-Length", "0"); self.end_headers()
    def log_message(self, *a): pass


class Node:
    def __init__(self, port, dir):
        self.port, self.dir = port, dir
        self.start()
    def start(self):
        self.p = subprocess.Popen(CMD + ["--no-browser", "--port", str(self.port), "--data", self.dir], stdout=subprocess.DEVNULL)
        until(lambda: self.alive(), "node starts")
    def alive(self):
        try: return self.get("/api/card")["card"]
        except OSError: return False
    def raw(self, method, path, body=None, headers=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=20)
        c.request(method, path, body, headers or {})
        r = c.getresponse()
        return r.status, r.read().decode()
    def get(self, path): return json.loads(self.raw("GET", path)[1])
    def post(self, path, ok=True, **body):
        s, t = self.raw("POST", path, json.dumps(body), {"Content-Type": "application/json"})
        assert (s == 200) == ok, (path, s, t)
        return json.loads(t)
    def up(self): return self.get("/api/updates?since=0")
    def contact(self, name): return next((c["conv"] for c in self.up()["meta"]["contacts"] if c["name"] == name), None)
    def msg(self, text, **kw): return next((m for m in self.up()["messages"] if m["text"] == text and all(m[k] == v for k, v in kw.items())), None)


def until(f, what, t=WAIT):
    end = time.time() + t
    while time.time() < end:
        r = f()
        if r: print("ok  ", what, flush=True); return r
        time.sleep(0.2)
    raise SystemExit("FAILED: " + what)


def check(c, what):
    if not c: raise SystemExit("FAILED: " + what)
    print("ok  ", what, flush=True)


hook = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Hook)
threading.Thread(target=hook.serve_forever, daemon=True).start()
tmp = tempfile.mkdtemp()
a, b = Node(18101, os.path.join(tmp, "a")), Node(18102, os.path.join(tmp, "b"))
try:
    for n, name, port in ((a, "Anna", kiss and kiss[0]), (b, "Jürgen", kiss and kiss[1])):
        n.post("/api/settings", name=name, lan={"enabled": not kiss, "port": 47999}, lora={"enabled": bool(kiss), "port": port or ""})
        until(lambda: any(l["up"] for l in n.up()["links"]), name + " link up")
    if kiss: until(lambda: "Wio" in a.up()["links"][0]["detail"], "modem reports its name")

    a.post("/api/advert"); b.post("/api/advert")
    ja = until(lambda: a.contact("Jürgen"), "Anna discovers Jürgen")
    ab = until(lambda: b.contact("Anna"), "Jürgen discovers Anna")

    a.post("/api/send", to=ja, text="Hallo Jürgen, grüß dich! 👋")
    m = until(lambda: b.msg("Hallo Jürgen, grüß dich! 👋"), "direct message arrives")
    check(m["sender"] == "Anna" and m["conv"] == ab, "sender is right")
    if kiss: check(m["snr"] == 6.25 and m["rssi"] == -87 and m["link"] == "LoRa", "signal values are reported")
    until(lambda: a.msg("Hallo Jürgen, grüß dich! 👋", status="delivered"), "delivery receipt")
    b.post("/api/send", to="Anna", text="Antwort über den Rückweg")
    until(lambda: a.msg("Antwort über den Rückweg"), "reply addressed by name")
    until(lambda: b.msg("Antwort über den Rückweg", status="delivered"), "receipt over learned path")

    a.post("/api/send", to="Public", text="An alle")
    m = until(lambda: b.msg("An alle"), "public channel")
    check(m["sender"] == "Anna", "channel sender")
    key = a.post("/api/channels", name="Privat")["conv"]
    secret = next(c["key"] for c in a.up()["meta"]["channels"] if c["conv"] == key)
    a.post("/api/send", to=key, text="noch geheim")
    time.sleep(3)
    check(not b.msg("noch geheim"), "private channel is unreadable without key")
    check(b.post("/api/channels", name="Privat", key=secret)["conv"] == key, "shared key gives same channel")
    a.post("/api/channels", name="#test")
    check(any(c["key"] == "9cd8fcf22a47333b591d96a2b848b73f" for c in a.up()["meta"]["channels"]), "hashtag key matches MeshCore docs")

    url = "http://127.0.0.1:%d/hook" % hook.server_address[1]
    b.post("/api/rules", source="any", action="webhook", target=url)
    b.post("/api/rules", source="contacts", contains="ALARM", action="mesh", target=key)
    # A rule in the opposite direction must not cause a loop.
    a.post("/api/rules", source="channels", action="mesh", target=ja)
    a.post("/api/send", to=ja, text="ALARM Keller")
    until(lambda: a.msg("↪ Anna: ALARM Keller", out=False, conv=key), "message forwarded into channel")
    h = until(lambda: next((x for x in hooks if "ALARM" in x[2]), None), "webhook called")
    j = json.loads(h[2])
    check(j["sender"] == "Anna" and j["text"] == "ALARM Keller" and j["type"] == "contact", "webhook content")
    f = until(lambda: (lambda x: x if len(x) == 2 and all(e["state"] == "ok" for e in x) else None)(b.msg("ALARM Keller").get("fwd", [])), "message shows where it was forwarded")
    check({e["kind"] for e in f} == {"web", "mesh"}, "forwarding kinds")
    time.sleep(4)
    check(sum("ALARM" in m["text"] for m in a.up()["messages"]) == 2, "no forwarding loop")

    if cert:
        srv = smtp_server.Server(*cert, "meshcore@example.org", "geheim-ß")
        box = dict(host="localhost", port=srv.port, user="meshcore@example.org")
        ziel = dict(to="ziel@example.org")
        rcpt = lambda: [m[1][9:-1] for m in srv.mails]
        box["from"] = "meshcore@example.org"
        a.post("/api/mail/settings", ok=False, **box)
        a.post("/api/mail/settings", ok=False, **{**box, "password": "x", "from": "a@b>\r\nRCPT TO:<c@d"})
        a.post("/api/mail/settings", **box, password="falsch")
        a.post("/api/mail/test", **ziel)
        until(lambda: "abgelehnt" in a.up()["meta"]["mail"]["test"], "wrong mail password is reported")
        a.post("/api/mail/settings", **box, password="geheim-ß")
        check("geheim-" not in json.dumps(a.up(), ensure_ascii=False), "mail password never leaves the program")
        a.post("/api/mail/settings", ok=False, **{**box, "host": "evil.example"})
        a.post("/api/mail/test", **ziel)
        until(lambda: a.up()["meta"]["mail"]["test"] == "Testmail verschickt an ziel@example.org", "test mail")
        a.post("/api/mail/test", ok=False, to="a@b, c@d")
        for bad in ("", "a@b>\r\nRCPT TO:<c@d", "ohne-at", "x@y.de, kaputt"): a.post("/api/rules", ok=False, source=key, action="mail", target=bad)
        rule = a.post("/api/rules", source=key, action="mail", target="ziel@example.org")
        b.post("/api/send", to="Public", text="nicht per Mail")
        until(lambda: a.msg("nicht per Mail"), "message in inactive channel")
        b.post("/api/send", to=key, text="Grüße vom Dach 🏠\nzweite Zeile")
        until(lambda: len(srv.mails) == 2, "channel message is mailed")
        sender, to, raw = srv.mails[1]
        mail = email.message_from_string(raw, policy=email.policy.default)
        body = mail.get_content()
        check(to == "RCPT TO:<ziel@example.org>" and mail["To"] == "ziel@example.org", "mail recipient")
        check(mail["Subject"] == "[MeshCore] Privat: Jürgen", "mail subject names channel and sender")
        check("Grüße vom Dach 🏠" in body and "zweite Zeile" in body and "Jürgen" in body and ja[2:] in body, "mail contains text and sender data")
        srv.busy = True
        b.post("/api/send", to=key, text="später")
        until(lambda: a.up()["meta"]["mail"]["error"] and a.up()["meta"]["mail"]["queued"] == 1, "mail waits while the server is busy")
        a.p.terminate(); a.p.wait(); time.sleep(1); srv.busy = False; srv.auth = "LOGIN"; a.start()
        until(lambda: len(srv.mails) == 3, "waiting mail is sent after restart, with AUTH LOGIN")
        stored = open(os.path.join(a.dir, "mail.json"), encoding="utf-8").read()
        check("geheim" not in stored, "mail password is not stored in clear text")
        a.post("/api/mail/settings", **{**box, "host": "127.0.0.1"}, password="geheim-ß")
        n = srv.logins
        a.post("/api/mail/test", **ziel)
        until(lambda: "Zertifikat" in a.up()["meta"]["mail"]["test"], "certificate for another name is refused")
        check(srv.logins == n, "no login without a valid certificate")
        a.post("/api/mail/settings", **box, password="geheim-ß")
        # different recipients per channel, several per rule, one of them unknown to the server
        until(lambda: any(l["up"] for l in b.up()["links"]) and any(l["up"] for l in a.up()["links"]), "links up")
        r = a.post("/api/rules", **{**rule, "target": "unbekannt@example.org; ziel@example.org\nZWEI@example.org, Ziel@example.org"})
        check(r["id"] == rule["id"] and r["target"] == "unbekannt@example.org, ziel@example.org, ZWEI@example.org", "address list is cleaned up")
        a.post("/api/rules", source="any", contains="Alarm", action="mail", target="ziel@example.org, chef@example.org, spaeter@example.org")
        pub = a.contact("Public") or next(c["conv"] for c in a.up()["meta"]["channels"] if c["name"] == "Public")
        a.post("/api/rules", source=pub, action="mail", target="public@example.org")
        n = len(srv.mails)
        b.post("/api/send", to="Public", text="nur Public")
        until(lambda: len(srv.mails) == n + 1, "second channel is mailed")
        check(rcpt()[n:] == ["public@example.org"], "each channel has its own recipient")
        b.post("/api/send", to=key, text="Alarm im Keller")
        until(lambda: len(srv.mails) == n + 4, "several recipients")
        time.sleep(2)
        check(sorted(rcpt()[n + 1:]) == ["ZWEI@example.org", "chef@example.org", "ziel@example.org"], "every address gets exactly one mail")
        check(all("@example.org" not in email.message_from_string(m[2])["To"].replace(m[1][9:-1], "") for m in srv.mails), "recipients do not see each other")
        st = {f["target"]: f["state"] for f in a.msg("Alarm im Keller")["fwd"] if f["kind"] == "mail"}
        check(st == {"unbekannt@example.org": "error", "ziel@example.org": "ok", "ZWEI@example.org": "ok", "chef@example.org": "ok", "spaeter@example.org": "wait"}, "state per address")
        u = a.up()["meta"]
        check(not u["mail"]["paused"] and not u["mail"]["error"], "one bad address does not stop the others")
        for x in u["rules"]:
            if x["action"] == "mail": a.post("/api/rules/remove", id=x["id"])
        until(lambda: a.up()["meta"]["mail"]["queued"] in (0, 1), "queue")
        rule = a.post("/api/rules", source="contacts", action="mail", target="ziel@example.org")
        until(lambda: any(l["up"] for l in b.up()["links"]) and any(l["up"] for l in a.up()["links"]), "links up")
        n = len(srv.mails)
        b.post("/api/send", to=ab, text="Direkt per Mail")
        until(lambda: len(srv.mails) == n + 1, "direct message is mailed")
        body = email.message_from_string(srv.mails[-1][2], policy=email.policy.default).get_content()
        check("Direktnachricht" in body and "nicht geprüft" not in body, "mail says it is a direct message")
        until(lambda: any(f["kind"] == "mail" and f["state"] == "ok" for f in a.msg("Direkt per Mail").get("fwd", [])), "message shows that it was mailed")
        a.post("/api/rules/remove", id=rule["id"])
        check("1. Jürgen (Absender)" in body and "2. Anna (dieser Knoten)" in body, "mail lists the stations of a direct message")
        check("Zuletzt bekannter Weg" in body, "last known route is marked as such")
        # a message that came over four repeaters, two of them known
        a.p.terminate(); a.p.wait(); time.sleep(1)
        ids = {"Hafen": "b2" + "1" * 62, "Turm": "a1" + "2" * 62, "Nord 1": "d4" + "3" * 62, "Nord 2": "d4" + "4" * 62}
        def edit(name, f):
            fn = os.path.join(a.dir, name); j = json.load(open(fn, encoding="utf-8")); f(j); json.dump(j, open(fn, "w", encoding="utf-8"))
        edit("contacts.json", lambda j: j.extend({"key": k, "name": n, "type": 2, "path_len": 255, "path": ""} for n, k in ids.items()))
        edit("config.json", lambda j: (j.setdefault("aliases", {}).update({ids["Turm"]: "Wasserturm"}), j["rules"].append(dict(id="w", enabled=True, source=key, contains="", action="mail", target="weg@example.org", format="json"))))
        edit("mail.json", lambda j: j.update(queue=[{"id": 900001, "to": "weg@example.org", "rule": "w"}, {"id": 900002, "to": "weg@example.org", "rule": "w"}]))
        with open(os.path.join(a.dir, "messages.jsonl"), "a", encoding="utf-8") as f:
            for i, extra in ((900001, {"hops": 4, "path": ["b2", "c7", "d4", "a1"]}), (900002, {"hops": -1})):
                f.write(json.dumps(dict(id=i, conv=key, out=False, sender="Lars", text="weit weg", status="received", time=int(time.time()), sender_time=1, link="LoRa", **extra)) + "\n")
        n = len(srv.mails)
        a.start()
        until(lambda: len(srv.mails) == n + 2, "queued mails with route")
        text = [email.message_from_string(m[2], policy=email.policy.default).get_content().replace("\r", "") for m in srv.mails[n:]]
        print(text[0])
        check("""Stationen:
  1. Lars (Absender)
  2. Hafen
  3. Unbekannter Repeater, Kennung c7
  4. Nicht eindeutig, Kennung d4: Nord 1 oder Nord 2
  5. Wasserturm (Turm)
  6. Anna (dieser Knoten)
""" in text[0] and "über 4 Repeater" in text[0], "mail lists all repeaters in order")
        check("Nicht erkennbar" in text[1], "mail says when the route is unknown")
        a.post("/api/rules/remove", id="w")
        for k in ids.values(): a.post("/api/contacts/remove", conv="c:" + k)
        # data of version 1.2
        a.p.terminate(); a.p.wait(); time.sleep(1)
        f = os.path.join(a.dir, "mail.json")
        old = json.load(open(f, encoding="utf-8"))
        mid = b.post("/api/send", to="Public", text="unterwegs")["id"] and max(m["id"] for m in [json.loads(l) for l in open(os.path.join(a.dir, "messages.jsonl"), encoding="utf-8")] if not m["out"] and m["conv"] == key)
        old.update(to="alt@example.org", channels=[key, "contacts"], queue=[mid])
        json.dump(old, open(f, "w", encoding="utf-8"))
        n = len(srv.mails)
        a.start()
        got = sorted((x["source"], x["target"], x["enabled"]) for x in a.up()["meta"]["rules"] if x["action"] == "mail")
        check(got == [(key, "alt@example.org", True), ("contacts", "alt@example.org", True)], "old recipient becomes forwarding rules")
        until(lambda: rcpt()[n:] == ["alt@example.org"], "mail waiting since the old version is sent")
        check("to" not in json.load(open(f, encoding="utf-8")), "old fields are gone")
        a.p.terminate(); a.p.wait(); time.sleep(1); a.start()
        check(sum(x["action"] == "mail" for x in a.up()["meta"]["rules"]) == 2, "migration runs once")
        for x in a.up()["meta"]["rules"]:
            if x["action"] == "mail": a.post("/api/rules/remove", id=x["id"])
        until(lambda: any(l["up"] for l in a.up()["links"]), "link up after migration")
        until(lambda: any(l["up"] for l in a.up()["links"]), "link up again")

    c = a.get("/api/card")["card"]
    b.post("/api/contacts/remove", conv=ab)
    check(not b.contact("Anna"), "contact removed")
    b.post("/api/contacts/import", card=c)
    check(b.contact("Anna"), "contact imported from link")
    bad = c[:60] + ("0" if c[60] != "0" else "1") + c[61:]
    b.post("/api/contacts/remove", conv=ab)
    b.post("/api/contacts/import", ok=False, card=bad)
    check(not b.contact("Anna"), "manipulated contact link is rejected")

    a.post("/api/send", ok=False, to=ja, text="x" * 161)
    a.post("/api/send", ok=False, to=ja, text="")
    a.post("/api/rules", ok=False, source="any", action="webhook", target="file:///etc/passwd")
    check(a.raw("POST", "/api/advert", "{}", {"Content-Type": "text/plain"})[0] == 403, "cross-site post refused")
    check(a.raw("GET", "/api/updates?since=0", headers={"Host": "evil.example"})[0] == 403, "foreign host name refused")
    check("private" not in json.dumps(a.up()).lower().replace("privat\"", ""), "private key not exposed")

    a.post("/api/settings", accent="#1450C8", theme="dark")
    a.post("/api/settings", ok=False, accent="blue")
    a.post("/api/settings", ok=False, accent="#12345g")
    check(a.up()["meta"]["settings"]["accent"] == "#1450C8", "accent colour is stored and checked")
    a.post("/api/settings", hide_parts=["DE-HE-", " DE-BY- ", "DE-HE-", ""])
    check(a.up()["meta"]["settings"]["hide_parts"] == ["DE-HE-", "DE-BY-"], "name parts are stored")
    a.post("/api/settings", ok=False, hide_parts=["x" * 33])
    a.post("/api/contacts/alias", conv=ja, alias=" Jürgen vom Turm ")
    alias = lambda: next(c.get("alias") for c in a.up()["meta"]["contacts"] if c["conv"] == ja)
    check(alias() == "Jürgen vom Turm" and a.contact("Jürgen") == ja, "display name is stored beside the device name")
    a.post("/api/contacts/alias", ok=False, conv=ja, alias="x" * 61)
    a.post("/api/contacts/alias", ok=False, conv=key, alias="Kanal")
    # packets, version
    a.post("/api/send", to="Public", text="Paketliste")
    until(lambda: a.get("/api/packets")["packets"], "packets are listed")
    p, full = a.get("/api/packets"), a.get("/api/packets?all=1")
    check(0 < len(p["packets"]) <= 200 and len(full["packets"]) >= len(p["packets"]) and full["total"] >= p["total"], "packet list for display and export")
    until(lambda: a.get("/api/packets")["packets"][0]["link"], "sent packets name their link")
    b.post("/api/contacts/import", card=c); a.post("/api/advert")
    b.post("/api/send", to=b.contact("Anna"), text="Paketinhalt"); b.post("/api/advert")
    def logged(type, what=""): return next((x for x in a.get("/api/packets?all=1")["packets"] if x["dir"] == "rx" and x["type"] == type and what in bytes.fromhex(x.get("plain", x["raw"])).decode("latin1")), None)
    x = until(lambda: logged("TXT", "Paketinhalt"), "export holds the decrypted direct message")
    check(x["contact"] == ja and not x["from_us"] and len(x["hash"]) == 16 and "Paketinhalt" not in bytes.fromhex(x["raw"]).decode("latin1"), "with its sender and the raw packet")
    check(bool(x.get("from")) != bool(kiss) and bool(x.get("airtime")) == bool(kiss), "neighbour address or time on air")
    check(until(lambda: logged("ADVERT"), "export holds an advert")["signature"] is True, "signature is checked")
    own = next(x for x in a.get("/api/packets?all=1")["packets"] if x["dir"] == "tx" and "Paketliste" in bytes.fromhex(x.get("plain", "")).decode("latin1"))
    check(own["channel"] == next(x["conv"] for x in a.up()["meta"]["channels"] if x["name"] == "Public"), "own channel message is readable")
    check("raw" not in p["packets"][0], "display list stays small")
    # path hash size of our own flood packets: top two bits of the path length byte
    size = lambda x: (bytes.fromhex(x["raw"])[1] >> 6) + 1
    check(size(own) == 1, "path hash size is 1 byte by default")
    for bad in (0, 4, 1.5): a.post("/api/settings", ok=False, lora={"path_hash_size": bad})
    received = a.up()["links"][0]["received"]
    for n in (2, 3, 1):
        a.post("/api/settings", lora={"path_hash_size": n})
        a.post("/api/send", to="Public", text=f"Kennung {n}"); time.sleep(1.1); a.post("/api/advert")
        def sent(type): return next((x for x in a.get("/api/packets?all=1")["packets"] if x["dir"] == "tx" and x["type"] == type and x["route"] == "FLOOD"), None)
        until(lambda: sent("GRP_TXT") and sent("ADVERT") and size(sent("GRP_TXT")) == size(sent("ADVERT")) == n, f"messages and adverts use {n} byte")
        until(lambda: b.msg(f"Kennung {n}"), "and arrive")
    check(a.up()["links"][0]["received"] >= received > 0, "changing it does not reconnect the links")
    v = a.get("/api/version")["version"]
    check(("## " + v + " (") in a.raw("GET", "/changelog.md")[1] and subprocess.run(CMD + ["--version"], capture_output=True, text=True).stdout.strip() == v, "program version " + v)
    # data of the former name
    home = os.path.join(tmp, "home"); names = ("MeshCore Node", "MeshCore Hub") if os.name == "nt" else (".meshcore-node", ".meshcore-hub")
    env = dict(os.environ, HOME=home, APPDATA=home)
    old, new = (os.path.join(home, x) for x in names)
    shutil.copytree(b.dir, old); key_b = json.load(open(os.path.join(old, "identity.json")))
    os.makedirs(new)
    q = subprocess.Popen(CMD + ["--no-browser", "--port", "18109"], stdout=subprocess.DEVNULL, env=env)
    until(lambda: os.path.exists(os.path.join(new, "identity.json")) and not os.path.exists(old), "data folder is taken over")
    d = Node.__new__(Node); d.port = 18109
    until(d.alive, "node starts with it")
    check(json.load(open(os.path.join(new, "identity.json"))) == key_b and d.up()["meta"]["public_key"] == b.up()["meta"]["public_key"], "identity is unchanged")
    q.terminate(); q.wait()
    # no standby
    if os.name == "nt":
        def requests(): return subprocess.run(["powercfg", "/requests"], capture_output=True).stdout.decode("cp850", "replace").lower().count(os.path.basename(CMD[0]).lower())
        check(requests() == 0, "standby is allowed by default")
        a.post("/api/settings", keep_awake=True)
        n = requests(); print("     power requests:", n)
        check(n >= 1 and a.up()["meta"]["settings"]["keep_awake"], "standby is prevented")
        a.post("/api/settings", name="Anna")
        check(requests() == n, "other settings leave it on")
        a.p.terminate(); a.p.wait(); time.sleep(1)
        check(requests() == 0, "request ends with the program")
        a.start()
        check(requests() == n, "standby is prevented again after a restart")
        a.post("/api/settings", keep_awake=False)
        check(requests() == 0, "standby is allowed again")
        until(lambda: any(l["up"] for l in a.up()["links"]), "link up again")
    else:
        a.post("/api/settings", ok=False, keep_awake=True)
        a.post("/api/settings", keep_awake=False)
    # contacts by public key
    pk = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
    a.post("/api/contacts/add", key=" " + pk.upper()[:32] + " " + pk[32:], name="Von Hand", type=2)
    c4 = next(x for x in a.up()["meta"]["contacts"] if x["conv"] == "c:" + pk)
    check(c4["name"] == "Von Hand" and c4["type"] == 2, "contact added by public key")
    for bad in (dict(key=pk, name="Doppelt"), dict(key=pk[:-1], name="kurz"), dict(key=pk[:-1] + "g", name="x"), dict(key="9cd8fcf22a47333b591d96a2b848b73f457b1bb1a3ea2453a885f9e5787765b1", name="kein Punkt"), dict(key=a.up()["meta"]["public_key"], name="ich"), dict(key="3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", name=""), dict(key="3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", name="x", type=9)):
        a.post("/api/contacts/add", ok=False, **bad)
    a.post("/api/contacts/remove", conv="c:" + pk)
    bpk = b.up()["meta"]["public_key"]
    a.post("/api/contacts/remove", conv=ja)
    a.post("/api/contacts/add", key=bpk, name="Jürgen von Hand")
    if not b.contact("Anna"): b.post("/api/contacts/add", key=a.up()["meta"]["public_key"], name="Anna")
    a.post("/api/send", to=ja, text="über den Schlüssel")
    until(lambda: a.msg("über den Schlüssel", status="delivered"), "message to a contact added by key")
    # own position
    pos = lambda n, name: next((x.get("pos") for x in n.up()["meta"]["contacts"] if x["name"] == name), None)
    a.post("/api/settings", ok=False, position={"enabled": True})
    a.post("/api/settings", ok=False, position={"enabled": True, "lat": 91, "lon": 0})
    b.post("/api/settings", position={"enabled": False, "lat": 50.43712, "lon": 8.67123})
    time.sleep(1.2); b.post("/api/advert")
    until(lambda: a.contact("Jürgen") == ja, "advert replaces the name given by hand")
    check(pos(a, "Jürgen") is None, "position stays private until switched on")
    b.post("/api/settings", position={"enabled": True, "lat": 50.43712, "lon": 8.67123, "decimals": 5})
    time.sleep(1.2); b.post("/api/advert")
    near = lambda p, q: p and all(abs(x - y) < 2e-6 for x, y in zip(p, q))
    until(lambda: near(pos(a, "Jürgen"), (50.43712, 8.67123)), "position is transmitted")
    a.post("/api/contacts/alias", conv=ja, alias="Jürgen vom Turm")      # went away with the contact
    b.post("/api/settings", position={"enabled": True, "lat": 50.43712, "lon": 8.67123, "decimals": 2})
    time.sleep(1.2); b.post("/api/advert")
    until(lambda: near(pos(a, "Jürgen"), (50.44, 8.67)), "position is rounded")
    check(b.up()["meta"]["settings"]["position"]["lat"] == 50.43712, "exact position stays local")
    m = max(a.up()["messages"], key=lambda m: m["id"] if not m["out"] else 0)
    a.post("/api/read", items={m["conv"]: m["id"], "ch:unknown": 1})
    check(a.up()["meta"]["read"] == {m["conv"]: m["id"]}, "read marks")

    b.post("/api/settings", repeat=True, lan={"enabled": True, "port": 47998})      # b now links two networks
    c3 = Node(18103, os.path.join(tmp, "c"))
    try:
        c3.post("/api/settings", name="Clara", lan={"enabled": True, "port": 47998})
        if not kiss: c3.post("/api/settings", lan={"enabled": False})
        else:
            until(lambda: all(l["up"] for l in b.up()["links"]), "bridge has both links")
            time.sleep(1.5)       # an advert equal to the contact link above would count as a duplicate
            a.post("/api/advert")
            h = until(lambda: next((x.get("heard") for x in c3.up()["meta"]["contacts"] if x["name"] == "Anna"), None), "Clara hears Anna through the bridge")
            check(h["path"] == [b.up()["meta"]["public_key"][:2 * len(bytes.fromhex(h["path"][0]))]] and h["link"] == "LAN", "route names the repeater")
            h = next(x["heard"] for x in b.up()["meta"]["contacts"] if x["name"] == "Anna")
            check(h["path"] == [] and h["snr"] == 6.25 and h["link"] == "LoRa", "direct neighbour with signal")
            a.post("/api/settings", lora={"path_hash_size": 3})
            a.post("/api/send", to="Public", text="drei Byte")
            m = until(lambda: c3.msg("drei Byte"), "the bridge forwards 3 byte paths")
            check(m["path"] == [b.up()["meta"]["public_key"][:6]] and m["hops"] == 1, "and adds 3 bytes of its key")
            time.sleep(1.1); c3.post("/api/advert")
            clara = until(lambda: a.contact("Clara"), "Anna hears Clara")
            for text in ("sucht den Weg", "kennt den Weg"):
                a.post("/api/send", to=clara, text=text)
                until(lambda: a.msg(text, status="delivered"), "delivered: " + text)
            sent = next(x for x in a.get("/api/packets?all=1")["packets"] if x["dir"] == "tx" and x["type"] == "TXT")
            check(sent["route"] == "DIRECT" and sent["hops"] == 1 and bytes.fromhex(sent["raw"])[1] == 0x81, "learned route keeps 3 byte entries")
    finally: c3.p.kill()

    b.p.terminate(); b.p.wait()
    a.post("/api/contacts/reset-path", conv=ja)
    a.post("/api/send", to=ja, text="niemand da")
    until(lambda: a.msg("niemand da", status="failed"), "undelivered message is marked", 90)
    pub = a.up()["meta"]["public_key"]
    time.sleep(5.5)
    a.p.terminate(); a.p.wait(); time.sleep(1); a.start()
    u = a.up()
    check(u["meta"]["public_key"] == pub and a.contact("Jürgen") == ja, "identity and contacts survive restart")
    check(alias() == "Jürgen vom Turm", "display name survives restart")
    a.post("/api/contacts/alias", conv=ja, alias="")
    check(alias() is None, "display name can be removed")
    check(a.msg("Antwort über den Rückweg") and len(u["meta"]["rules"]) == 1, "history and rules survive restart")
    print("ALL PASSED")
finally:
    for n in (a, b): n.p.kill()
