"use strict";
// Export of the radio log (PDF, CSV) and the packet monitor (CSV, Excel) and the repeaters (Excel). Loaded on first use, works without internet.
// Shares the globals of index.html (S, name, resolve, ...).

// ---- What is exported ----
const pad = n => String(n).padStart(2, "0");
const fullDate = t => { const d = new Date(t * 1000); return pad(d.getDate()) + "." + pad(d.getMonth() + 1) + "." + d.getFullYear(); };
const fullTime = t => { const d = new Date(t * 1000); return pad(d.getHours()) + ":" + pad(d.getMinutes()) + ":" + pad(d.getSeconds()); };
const fileStamp = () => { const d = new Date(); return d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()) + "_" + pad(d.getHours()) + pad(d.getMinutes()); };
const stationName = m => m.out ? S.meta.settings.name : m.sender || "Unbekannt";
const convText = m => isCh(m.conv) ? name(m.conv) || "Entfernter Kanal" : m.out ? "Direkt an " + (label(m.conv) || "?") : "Direkt";
const viaText = m => m.out ? "" : wayText(m.path, m.hops);
const withId = p => { const r = resolve(p); return r.id.startsWith("u:") ? r.name : r.name + ", Kennung " + p; };
const FWD = { ok: "erledigt", wait: "wartet", error: "fehlgeschlagen" };
function forwardText(f) {
  const to = f.kind === "mail" ? "Mail" + (f.target ? " an " + f.target : "") : f.kind === "web" ? "Webadresse " + f.target : "Netz, " + (label(f.target) || "entferntes Ziel");
  return to + ": " + FWD[f.state] + ", " + fullDate(f.time) + " " + fullTime(f.time);
}

function download(blob, file) {
  const a = document.createElement("a"), url = URL.createObjectURL(blob);
  a.href = url;
  a.download = file;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
  toast("Gespeichert im Download-Ordner: " + file);
}

// ---- CSV (semicolon and byte order mark: opens correctly in a German Excel) ----
function csvCell(v) {
  let t = v === undefined || v === null ? "" : typeof v === "number" ? String(v).replace(".", ",") : String(v);
  if (typeof v !== "number" && /^[\s]*[=+\-@\t\r]/.test(t)) t = "'" + t;      // texts from the air must not run as formulas
  return /[";\r\n]/.test(t) || t !== t.trim() ? '"' + t.replace(/"/g, '""') + '"' : t;
}
function exportCsv(list) {
  const head = ["Nummer", "Datum", "Uhrzeit", "Richtung", "Station", "Anzeigename", "Kanal", "Nachricht", "Status", "Weg", "Anzahl Repeater", "Repeater", "Verbindung", "SNR (dB)", "RSSI (dBm)", "Uhr des Absenders", "Weitergeleitet"];
  const rows = list.map(m => [m.id, fullDate(m.time), fullTime(m.time), m.out ? "gesendet" : "empfangen", stationName(m), m.out ? "" : person(m) || "", convText(m), m.text, m.out ? OUT[m.status] : "", viaText(m),
    m.out || m.hops < 0 ? "" : m.hops, (m.path || []).map(withId).join(" > "), m.out ? "" : linkName(m.link), m.snr, m.rssi, m.out ? "" : fullDate(m.sender_time) + " " + fullTime(m.sender_time), (m.fwd || []).map(forwardText).join(" | ")]);
  saveCsv([head, ...rows], "Funkbuch_");
}
function saveCsv(rows, file) { download(new Blob(["\ufeff" + rows.map(r => r.map(csvCell).join(";")).join("\r\n") + "\r\n"], { type: "text/csv;charset=utf-8" }), file + fileStamp() + ".csv"); }

// ---- Packet monitor: everything a packet reveals, see docs/packet_format.md and docs/payloads.md ----
const MEANING = { REQ: "Anfrage", RESPONSE: "Antwort", TXT: "Direktnachricht", ACK: "Quittung", ADVERT: "Ankündigung", GRP_TXT: "Kanalnachricht", GRP_DATA: "Kanaldaten", ANON_REQ: "Anmeldung oder anonyme Anfrage", PATH: "Weginformation", TRACE: "Wegmessung", MULTIPART: "Teil einer Paketfolge", CONTROL: "Steuerpaket", RAW: "Eigenes Format" };
const KIND = Object.keys(MEANING).slice(0, 12), TEXTKIND = ["Text", "Befehl oder Antwort", "Signierter Text", "Befehl"];
const REQUEST = { 1: "Statistik", 2: "Verbindung halten", 3: "Telemetrie", 4: "Messwerte im Zeitraum", 5: "Zugriffsliste", 6: "Nachbarn", 8: "Telemetrie abonnieren", 9: "Telemetrie abbestellen" };
const hexOf = b => [...b].map(x => x.toString(16).padStart(2, "0")).join(""), bytesOf = t => Uint8Array.from((t || "").match(/../g) || [], x => parseInt(x, 16));
const x0 = t => t ? "0x" + t : "";          // keeps Excel from reading 12e4 as a number
// Reads little-endian fields one after the other and throws at the end of the data.
class Reader {
  constructor(b) { this.b = b; this.i = 0; }
  get left() { return this.b.length - this.i; }
  take(n = this.left) { if (n > this.left) throw new RangeError("zu kurz"); const r = this.b.subarray(this.i, this.i + n); this.i += n; return r; }
  hex(n) { return hexOf(this.take(n)); }
  int(n, signed) { const v = this.take(n).reduce((s, x, i) => s + x * 2 ** (8 * i), 0); return signed && v >= 2 ** (8 * n - 1) ? v - 2 ** (8 * n) : v; }
  text() { const r = this.take(), e = r.indexOf(0); return new TextDecoder().decode(e < 0 ? r : r.subarray(0, e)); }
}
const when = s => ({ at: s });              // a date in a cell
function whoFits(hash) {                    // a hash is only the start of a key, so several devices can fit
  const l = S.meta.contacts.filter(c => c.conv.slice(2).startsWith(hash)).map(full);
  if (S.meta.public_key.startsWith(hash)) l.unshift(S.meta.settings.name);
  return l.length ? "möglich: " + l.join(" oder ") : "";
}
function readPath(r) {
  const n = r.int(1), size = (n >> 6) + 1;
  return Array.from({ length: n & 63 }, () => r.hex(size));
}
const hops = l => l.map(x0).join(", "), hopNames = l => l.map(p => resolve(p).name).join(", ");
const snrs = b => [...b].map(x => de((x > 127 ? x - 256 : x) / 4, 2) + " dB").join(", ");
function readPacket(k) {
  const o = { more: [] }, add = (a, b) => { if (b !== undefined && b !== "") o.more.push(a + ": " + b); }, me = S.meta.settings.name;
  try {
    const r = new Reader(bytesOf(k.raw));
    o.head = r.hex(1);
    const head = parseInt(o.head, 16), transport = (head & 3) === 0 || (head & 3) === 3;
    o.version = (head >> 6) + 1;
    if (transport) { o.code1 = r.int(2); o.code2 = r.int(2); }
    const at = r.i, path = readPath(r);
    o.hashSize = (r.b[at] >> 6) + 1;
    const body = r.take(), d = new Reader(body), plain = k.plain && new Reader(bytesOf(k.plain)), type = k.type;
    o.body = hexOf(body); o.size = body.length;
    if (type === "TRACE") add("Gemessener SNR je Strecke", snrs(r.b.subarray(at + 1, r.b.length - body.length))); else o.path = path;
    o.state = "nicht verschlüsselt";
    if (["REQ", "RESPONSE", "TXT", "PATH"].includes(type)) {
      o.state = "verschlüsselt";
      o.toHash = d.hex(1); o.fromHash = d.hex(1); o.mac = d.hex(2);
      const other = k.contact && (label(k.contact) || "Entfernter Kontakt");
      o.sender = !other ? whoFits(o.fromHash) : k.from_us ? me : other;
      o.receiver = !other ? whoFits(o.toHash) : k.from_us ? other : me;
      if (other) o.key = k.from_us ? S.meta.public_key : k.contact.slice(2);
    } else if (type === "GRP_TXT" || type === "GRP_DATA") {
      o.state = "verschlüsselt";
      o.channelHash = d.hex(1); o.mac = d.hex(2);
      if (k.channel) o.channel = name(k.channel) || "Entfernter Kanal";
    } else if (type === "ANON_REQ") {
      o.state = "verschlüsselt";
      o.toHash = d.hex(1); o.receiver = whoFits(o.toHash);
      o.key = d.hex(32); o.fromHash = o.key.slice(0, 2); o.mac = d.hex(2);
      o.sender = label("c:" + o.key) || "";
    } else if (type === "ACK") {
      o.ack = d.hex(4);
      if (d.left) add("Zusatz", x0(d.hex()));
    } else if (type === "ADVERT") {
      o.key = d.hex(32); o.fromHash = o.key.slice(0, 2);
      o.clock = when(d.int(4)); o.signature = d.hex(64);
      o.genuine = k.signature === undefined ? "" : k.signature ? "gültig" : "ungültig";
      o.sender = label("c:" + o.key) || (o.key === S.meta.public_key ? me : "");
      if (d.left) {
        const f = d.int(1);
        o.device = TYPES[f & 15] || "Art " + (f & 15);
        if (f & 16) { o.lat = d.int(4, true) / 1e6; o.lon = d.int(4, true) / 1e6; }
        if (f & 32) add("Merkmal 1", d.int(2));
        if (f & 64) add("Merkmal 2", d.int(2));
        if (f & 128) { o.text = d.text(); o.sender ||= o.text; }
      }
    } else if (type === "TRACE") {
      add("Kennung", x0(d.hex(4))); add("Prüfwert", x0(d.hex(4)));
      const size = 1 << (d.int(1) & 3);
      o.path = []; while (d.left >= size) o.path.push(d.hex(size));
    } else if (type === "MULTIPART") {
      const f = d.int(1);
      add("Noch folgende Teile", f >> 4); add("Enthaltener Typ", KIND[f & 15] || f & 15);
      if ((f & 15) === 3) o.ack = d.hex(4);
    } else if (type === "CONTROL") {
      const f = d.int(1), sub = f >> 4;
      if (sub === 8) {
        const mask = d.int(1);
        add("Art", "Suche nach Geräten"); add("Gesucht", Object.entries(TYPES).filter(([i]) => mask >> i & 1).map(x => x[1]).join(", "));
        add("Kennung", x0(d.hex(4)));
        if (d.left >= 4) { const t = d.int(4); if (t) add("Seit", fullDate(t) + " " + fullTime(t)); }
      } else if (sub === 9) {
        add("Art", "Antwort auf Suche"); o.device = TYPES[f & 15] || "Art " + (f & 15);
        add("SNR beim Gegenüber", snrs(d.take(1))); add("Kennung", x0(d.hex(4)));
        o.key = d.hex(); o.fromHash = o.key.slice(0, 2);
        const c = S.meta.contacts.filter(c => c.conv.slice(2).startsWith(o.key)); if (c.length === 1) o.sender = full(c[0]);
      } else add("Unterart", sub);
    }
    if (plain) { o.state = "entschlüsselt"; o.plain = k.plain; readPlain(type, plain, o, add); }
  } catch (e) { if (!(e instanceof RangeError)) throw e; add("Hinweis", "Paket ist unvollständig oder hat ein unbekanntes Format"); }
  return o;
}
function readPlain(type, r, o, add) {
  if (type === "TXT" || type === "GRP_TXT") {
    o.clock = when(r.int(4));
    const f = r.int(1);
    o.attempt = (f & 3) + 1; add("Textart", TEXTKIND[f >> 2] || f >> 2);
    if (type === "TXT" && f >> 2 === 2) { const p = r.hex(4); add("Verfasser", whoFits(p) || "Unbekannt " + p); }
    o.text = r.text();
    const m = type === "GRP_TXT" && o.text.match(/^([^]*?): ([^]*)$/);
    if (m) [, o.sender, o.text] = m;
  } else if (type === "GRP_DATA") { add("Datenart", x0(r.int(2).toString(16).padStart(4, "0"))); add("Daten", x0(r.hex(r.int(1)))); }
  else if (type === "REQ") { o.clock = when(r.int(4)); const t = r.int(1); add("Anfrage", REQUEST[t] || "Art " + t); }
  else if (type === "RESPONSE") add("Gehört zu Anfrage", x0(r.hex(4)));
  else if (type === "PATH") {
    const p = readPath(r), t = r.int(1) & 15;
    add("Übermittelter Weg", p.length ? hopNames(p) + " (" + hops(p) + ")" : "direkt");
    if (t === 3) o.ack = r.hex(4); else if (t !== 15) add("Zusatz", MEANING[KIND[t]] || "Art " + t);
  }
}
const links = l => l ? l.split("+").map(linkName).join(" und ") : "";
// Title, width, value of k = packet as reported by the program, o = its decoded content
const PKT = [
  ["Nummer", 10, k => k.number], ["Datum", 12, k => ({ day: k.time_ms })], ["Uhrzeit", 14, k => ({ clock: k.time_ms })], ["Richtung", 12, k => DIR[k.dir]], ["Verbindung", 14, k => links(k.link)], ["Gegenstelle", 21, k => k.from],
  ["Typ", 12, k => k.type], ["Bedeutung", 18, k => MEANING[k.type]], ["Art", 10, k => k.route], ["Repeater", 11, (k, o) => k.type === "TRACE" ? o.path?.length : k.hops], ["Weg (Kennungen)", 20, (k, o) => hops(o.path || [])], ["Weg (Namen)", 30, (k, o) => hopNames(o.path || [])],
  ["Byte", 8, k => k.raw.length / 2], ["SNR (dB)", 11, k => k.snr], ["RSSI (dBm)", 13, k => k.rssi], ["Sendezeit (ms)", 16, k => k.airtime],
  ["Paket-ID", 21, k => x0(k.hash)], ["Exemplar", 11, k => k.copy], ["Exemplare gesamt", 18, k => k.copies],
  ["Absender", 26, (k, o) => o.sender], ["Absender-Kennung", 19, (k, o) => x0(o.fromHash)], ["Empfänger", 26, (k, o) => o.receiver], ["Empfänger-Kennung", 20, (k, o) => x0(o.toHash)], ["Kanal", 18, (k, o) => o.channel], ["Kanal-Kennung", 16, (k, o) => x0(o.channelHash)],
  ["Verschlüsselung", 21, (k, o) => o.state], ["Inhalt", 50, (k, o) => o.text], ["Uhr des Absenders", 21, (k, o) => o.clock], ["Versuch", 10, (k, o) => o.attempt], ["Quittung", 13, (k, o) => x0(o.ack)],
  ["Öffentlicher Schlüssel", 30, (k, o) => o.key], ["Gerätetyp", 12, (k, o) => o.device], ["Breitengrad", 13, (k, o) => o.lat], ["Längengrad", 13, (k, o) => o.lon], ["Signatur", 11, (k, o) => o.genuine], ["Signatur (hex)", 30, (k, o) => x0(o.signature)], ["Weitere Angaben", 50, (k, o) => o.more.join("; ")],
  ["Prüfcode", 11, (k, o) => x0(o.mac)], ["Kopfbyte", 11, (k, o) => x0(o.head)], ["Protokollversion", 17, (k, o) => o.version], ["Byte je Kennung", 17, (k, o) => o.hashSize], ["Transportcode 1", 17, (k, o) => o.code1], ["Transportcode 2", 17, (k, o) => o.code2],
  ["Nutzdaten (Byte)", 17, (k, o) => o.size], ["Nutzdaten (hex)", 40, (k, o) => x0(o.body)], ["Entschlüsselt (hex)", 40, (k, o) => x0(o.plain)], ["Ganzes Paket (hex)", 40, k => x0(k.raw)],
];
async function packetRows() {
  const list = (await api("packets?all=1")).packets, seen = new Map();
  for (const k of [...list].reverse()) { k.copy = (seen.get(k.hash) || 0) + 1; seen.set(k.hash, k.copy); }
  return list.map(k => { k.copies = seen.get(k.hash); const o = readPacket(k); return PKT.map(c => c[2](k, o)); });
}
async function exportPacketsCsv() {
  const cell = v => typeof v !== "object" || v === null ? v : v.at !== undefined ? fullDate(v.at) + " " + fullTime(v.at) : v.day ? fullDate(v.day / 1000) : fullTime(v.clock / 1000) + "," + String(v.clock % 1000).padStart(3, "0");
  saveCsv([PKT.map(c => c[0]), ...(await packetRows()).map(r => r.map(cell))], "Paketmonitor_");
}
async function exportPacketsXlsx() {
  const local = excelTime;
  const cell = v => typeof v !== "object" || v === null ? v : v.at !== undefined ? { v: local(v.at * 1000), s: 4 } : v.day ? { v: Math.floor(local(v.day)), s: 2 } : { v: local(v.clock) % 1, s: 3 };
  download(await xlsx([["Paketmonitor", PKT, (await packetRows()).map(r => r.map(cell))]]), "Paketmonitor_" + fileStamp() + ".xlsx");
}

// ---- Repeaters: one row each, and a second sheet with every measured leg of the way ----
const ACCESS = { admin: "Administrator", read: "Leserecht", guest: "Gast", none: "nur öffentliche Angaben" }, LOOP = { off: "aus", minimal: "gering", moderate: "mittel", strict: "streng" };
const at = t => t ? { at: t } : undefined, number = x => x === undefined || x === "" || isNaN(parseFloat(x)) ? undefined : Math.round(parseFloat(x) * 1e6) / 1e6, yes = x => x === undefined ? undefined : x === true || x === "on" ? "an" : "aus";
// The measured legs: first from us to the repeater, then back. A leg over the network has no signal.
function repLegs(r) {
  const p = r.trace?.path || [], k = (p.length - 1) / 2, n = i => i === k ? full(r.c) : withId(p[i]), me = S.meta.settings.name + " (dieser Knoten)";
  return (r.trace?.snr || []).map((snr, i) => ({ r, number: i <= k ? i + 1 : i - k, back: i > k, from: i ? n(i - 1) : me, to: i < p.length ? n(i) : me, snr }));
}
// What only the repeater knows, and for its radio settings what follows from hearing it directly
function repRadio(r) {
  const [f, bw, sf, cr] = (r.config.settings?.radio || "").split(","), L = S.meta.settings.lora;
  return cr ? { f, bw, sf, cr, from: "vom Repeater gelesen" } : r.rx?.link === "LoRa" ? { f: L.freq_mhz, bw: L.bw_khz, sf: L.sf, from: "wie eigenes Modem" } : {};
}
const set = k => r => number(r.config.settings?.[k]), state = (k, f = 1) => r => r.config.status?.[k] === undefined ? undefined : Math.round(r.config.status[k] * f * 1000) / 1000;
const back = r => repLegs(r).filter(l => l.back), weakest = l => l.some(x => x.snr !== null) ? Math.min(...l.filter(x => x.snr !== null).map(x => x.snr)) : undefined;
const spot = r => +r.config.settings?.lat || +r.config.settings?.lon ? [number(r.config.settings.lat), number(r.config.settings.lon)] : r.c.pos || [];
const REPCOLS = [
  ["Repeater", 28, r => r.c.name], ["Anzeigename", 22, r => r.c.alias], ["Kennung", 11, r => x0(r.conv.slice(2, 8))], ["Öffentlicher Schlüssel", 30, r => x0(r.conv.slice(2))], ["Zuletzt gehört", 21, r => at(r.seen)],
  ["Stationen im Weg", 18, r => r.way?.length], ["Weg zu dir (Namen)", 40, r => r.way && (r.way.length ? r.way.map(repName).join(", ") : "direkt")], ["Weg zu dir (Kennungen)", 24, r => r.way && hops(r.way)], ["Zuletzt auf diesem Weg gehört", 30, r => at(r.c.heard?.time)], ["Verbindung", 14, r => links(r.c.heard?.link || r.rx?.link)],
  ["Direkt: SNR bei dir (dB)", 25, r => r.rx?.snr], ["Direkt: RSSI bei dir (dBm)", 27, r => r.rx?.rssi], ["Direkt: gemessen", 21, r => r.rx?.snr === undefined ? undefined : at(r.rx.time)], ["Direkt: dein SNR beim Repeater (dB)", 35, r => r.tx?.snr], ["Direkt: dort gemessen", 23, r => at(r.tx?.time)],
  ["Nächste Station zu dir", 32, r => back(r)[0]?.to], ["SNR bei nächster Station (dB)", 30, r => back(r)[0]?.snr], ["Schwächste Strecke zu dir, SNR (dB)", 35, r => weakest(back(r))], ["Schwächste Strecke zum Repeater, SNR (dB)", 42, r => weakest(repLegs(r).filter(l => !l.back))], ["Strecken gemessen", 21, r => at(r.trace?.time)],
  ["Letzte Strecke zu dir: SNR (dB)", 31, r => r.c.heard?.snr], ["Letzte Strecke zu dir: RSSI (dBm)", 33, r => r.c.heard?.rssi],
  ["Abgefragt", 21, r => at(r.config_time)], ["Zugriff", 25, r => ACCESS[r.config.role]], ["Einstellungen gelesen", 23, r => at(r.config.settings_time)], ["Letzte Meldung", 40, r => r.error],
  ["Frequenz (MHz)", 16, r => number((+repRadio(r).f).toFixed(3))], ["Bandbreite (kHz)", 18, r => number(repRadio(r).bw)], ["Spreizfaktor", 14, r => number(repRadio(r).sf)], ["Coderate", 11, r => number(repRadio(r).cr)], ["Herkunft der Funkwerte", 24, r => repRadio(r).from],
  ["Sendeleistung (dBm)", 21, set("tx")], ["Höchste Sendezeit (%)", 23, set("dutycycle")], ["Weitergabe", 13, r => yes(r.config.settings?.repeat ?? r.config.forwards)], ["Höchstens Stationen", 21, set("flood.max")], ["Eigene Kennung (Byte)", 23, r => r.config.settings?.["path.hash.mode"] === undefined ? undefined : +r.config.settings["path.hash.mode"] + 1], ["Schleifenschutz", 17, r => LOOP[r.config.settings?.["loop.detect"]] || r.config.settings?.["loop.detect"]],
  ["Ankündigung im Netz (alle … Std., 0 = nie)", 41, set("flood.advert.interval")], ["Ankündigung in der Nähe (alle … Min., 0 = nie)", 45, set("advert.interval")], ["Verzögerung Flood", 20, set("txdelay")], ["Verzögerung Direct", 20, set("direct.txdelay")], ["Verzögerung Empfang", 21, set("rxdelay")],
  ["Regionen", 24, r => r.config.regions?.split(",").map(x => x === "*" ? "alle ohne Region" : x).join(", ")], ["Brücke", 11, r => r.config.bridge || (r.config.bridge === "" ? "keine" : undefined)], ["Breitengrad", 13, r => spot(r)[0]], ["Längengrad", 13, r => spot(r)[1]],
  ["Firmware", 14, r => r.config.version], ["Firmware vom", 16, r => r.config.build], ["Gerät", 26, r => r.config.board], ["Betreiber", 34, r => r.config.owner?.replace(/\s*\n\s*/g, ", ")], ["Abweichung der Uhr (s)", 24, r => r.config.clock],
  ["Akku (V)", 11, state("battery_mv", .001)], ["Laufzeit (Std.)", 16, state("uptime", 1 / 3600)], ["Grundrauschen (dBm)", 21, state("noise")], ["Zuletzt empfangen: SNR (dB)", 28, state("last_snr")], ["Zuletzt empfangen: RSSI (dBm)", 30, state("last_rssi")],
  ["Pakete empfangen", 19, state("received")], ["davon Flood", 13, state("received_flood")], ["davon Direct", 14, state("received_direct")], ["Pakete gesendet", 18, state("sent")], ["davon Flood gesendet", 22, state("sent_flood")], ["davon Direct gesendet", 23, state("sent_direct")],
  ["Doppelte Flood", 16, state("double_flood")], ["Doppelte Direct", 17, state("double_direct")], ["Empfangsfehler", 16, state("errors")], ["Fehlerkennzeichen", 19, state("events")], ["Warteschlange", 15, state("queue")], ["Sendezeit gesamt (Min.)", 24, state("airtime", 1 / 60)], ["Empfangszeit gesamt (Min.)", 27, state("airtime_rx", 1 / 60)],
];
const LEGCOLS = [
  ["Repeater", 28, l => full(l.r.c)], ["Richtung", 18, l => l.back ? "zu dir" : "zum Repeater"], ["Strecke", 10, l => l.number], ["Von", 38, l => l.from], ["Nach (misst den Empfang)", 38, l => l.to], ["SNR (dB)", 11, l => l.snr], ["Hinweis", 22, l => l.snr === null ? "über Netzwerk" : ""], ["Gemessen", 21, l => at(l.r.trace.time)],
];
async function exportRepeatersXlsx(list) {
  const rows = (cols, items) => items.map(x => cols.map(c => c[2](x)).map(v => v && typeof v === "object" ? { v: excelTime(v.at * 1000), s: 4 } : v)), legs = list.flatMap(repLegs);
  download(await xlsx([["Repeater", REPCOLS, rows(REPCOLS, list)], ["Teilstrecken", LEGCOLS, rows(LEGCOLS, legs)]]), "Repeater_" + fileStamp() + ".xlsx");
}

// ---- Excel: sheets with a fixed header row and filters. An .xlsx file is a ZIP archive of XML files. ----
const excelTime = ms => (ms - new Date(ms).getTimezoneOffset() * 60000) / 864e5 + 25569;
function xlsx(sheets) {       // [name, columns, rows]; names without spaces
  const esc = t => String(t).replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\ufffe\uffff]/g, "").replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
  const col = c => (c > 25 ? String.fromCharCode(64 + Math.floor(c / 26)) : "") + String.fromCharCode(65 + c % 26), ref = (c, r) => col(c) + r;
  const text = (t, at, s) => `<c r="${at}"${s ? ` s="${s}"` : ""} t="inlineStr"><is><t xml:space="preserve">${esc(t)}</t></is></c>`;
  const cell = (v, at) => v === undefined || v === null || v === "" ? "" : typeof v === "number" ? `<c r="${at}"><v>${v}</v></c>` : typeof v === "object" ? `<c r="${at}" s="${v.s}"><v>${v.v}</v></c>` : text(v, at);
  const X = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n', M = "http://schemas.openxmlformats.org/spreadsheetml/2006/main", O = "http://schemas.openxmlformats.org/officeDocument/2006/relationships", R = "http://schemas.openxmlformats.org/package/2006/relationships", T = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
  return zip([
    ["[Content_Types].xml", X + `<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="${T}sheet.main+xml"/>${sheets.map((_, n) => `<Override PartName="/xl/worksheets/sheet${n + 1}.xml" ContentType="${T}worksheet+xml"/>`).join("")}<Override PartName="/xl/styles.xml" ContentType="${T}styles+xml"/></Types>`],
    ["_rels/.rels", X + `<Relationships xmlns="${R}"><Relationship Id="rId1" Type="${O}/officeDocument" Target="xl/workbook.xml"/></Relationships>`],
    ["xl/workbook.xml", X + `<workbook xmlns="${M}" xmlns:r="${O}"><sheets>${sheets.map((s, n) => `<sheet name="${esc(s[0])}" sheetId="${n + 1}" r:id="rId${n + 1}"/>`).join("")}</sheets><definedNames>${sheets.map((s, n) => `<definedName name="_xlnm._FilterDatabase" localSheetId="${n}" hidden="1">${esc(s[0])}!$A$1:$${col(s[1].length - 1)}$${s[2].length + 1}</definedName>`).join("")}${sheets.map((s, n) => `<definedName name="_xlnm.Print_Titles" localSheetId="${n}">${esc(s[0])}!$1:$1</definedName>`).join("")}</definedNames></workbook>`],
    ["xl/_rels/workbook.xml.rels", X + `<Relationships xmlns="${R}">${sheets.map((_, n) => `<Relationship Id="rId${n + 1}" Type="${O}/worksheet" Target="worksheets/sheet${n + 1}.xml"/>`).join("")}<Relationship Id="rId${sheets.length + 1}" Type="${O}/styles" Target="styles.xml"/></Relationships>`],
    ["xl/styles.xml", X + `<styleSheet xmlns="${M}"><numFmts count="3"><numFmt numFmtId="164" formatCode="dd\\.mm\\.yyyy"/><numFmt numFmtId="165" formatCode="hh:mm:ss.000"/><numFmt numFmtId="166" formatCode="dd\\.mm\\.yyyy\\ hh:mm:ss"/></numFmts><fonts count="2"><font><sz val="11"/><name val="Calibri"/></font><font><b/><sz val="11"/><name val="Calibri"/></font></fonts><fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills><borders count="2"><border><left/><right/><top/><bottom/><diagonal/></border><border><left/><right/><top/><bottom style="medium"><color auto="1"/></bottom><diagonal/></border></borders><cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs><cellXfs count="5"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/><xf numFmtId="0" fontId="1" fillId="0" borderId="1" xfId="0" applyFont="1" applyBorder="1"/><xf numFmtId="164" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/><xf numFmtId="165" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/><xf numFmtId="166" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/></cellXfs><cellStyles count="1"><cellStyle name="Standard" xfId="0" builtinId="0"/></cellStyles></styleSheet>`],
    ...sheets.map(([, cols, rows], n) => ["xl/worksheets/sheet" + (n + 1) + ".xml", X + `<worksheet xmlns="${M}"><dimension ref="A1:${ref(cols.length - 1, rows.length + 1)}"/><sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/><selection pane="bottomLeft" activeCell="A2" sqref="A2"/></sheetView></sheetViews><cols>${cols.map((c, i) => `<col min="${i + 1}" max="${i + 1}" width="${c[1]}" customWidth="1"/>`).join("")}</cols><sheetData><row r="1">${cols.map((c, i) => text(c[0], ref(i, 1), 1)).join("")}</row>${rows.map((r, j) => `<row r="${j + 2}">${r.map((v, i) => cell(v, ref(i, j + 2))).join("")}</row>`).join("")}</sheetData><autoFilter ref="A1:${ref(cols.length - 1, rows.length + 1)}"/><pageSetup paperSize="9" orientation="landscape"/></worksheet>`]),
  ]);
}
// ZIP archive
async function zip(files) {
  const table = Array.from({ length: 256 }, (_, n) => { for (let i = 0; i < 8; i++) n = n & 1 ? 0xEDB88320 ^ n >>> 1 : n >>> 1; return n >>> 0; });
  const crc = b => { let c = ~0; for (const x of b) c = table[(c ^ x) & 255] ^ c >>> 8; return ~c >>> 0; };
  const d = new Date(), date = d.getFullYear() - 1980 << 9 | d.getMonth() + 1 << 5 | d.getDate(), clock = d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1;
  const record = (sig, f) => { const b = new DataView(new ArrayBuffer(4 + f.reduce((n, x) => n + x[1], 0))); b.setUint32(0, sig, true); let o = 4; for (const [v, n] of f) { n === 4 ? b.setUint32(o, v, true) : b.setUint16(o, v, true); o += n; } return b; };
  const body = [], dir = [], size = l => l.reduce((n, x) => n + x.byteLength, 0), utf8 = new TextEncoder();
  for (const [file, text] of files) {
    const n = utf8.encode(file), b = utf8.encode(text), at = size(body);
    const z = new Uint8Array(await new Response(new Blob([b]).stream().pipeThrough(new CompressionStream("deflate-raw"))).arrayBuffer());
    const same = [[20, 2], [0, 2], [8, 2], [clock, 2], [date, 2], [crc(b), 4], [z.length, 4], [b.length, 4], [n.length, 2], [0, 2]];
    body.push(record(0x04034b50, same), n, z);
    dir.push(record(0x02014b50, [[20, 2], ...same, [0, 2], [0, 2], [0, 2], [0, 4], [at, 4]]), n);
  }
  return new Blob([...body, ...dir, record(0x06054b50, [[0, 2], [0, 2], [files.length, 2], [files.length, 2], [size(dir), 4], [size(body), 4], [0, 2]])], { type: "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" });
}

// ---- PDF ----
let pdfReady;
function loadPdf() {
  const script = new Promise((ok, no) => document.head.append(h("script", { src: "/jspdf.js", onload: ok, onerror: () => no(new Error("Der PDF-Export lässt sich nicht laden")) })));
  const font = async file => { const b = new Uint8Array(await (await fetch(file)).arrayBuffer()); let s = ""; for (let i = 0; i < b.length; i += 8192) s += String.fromCharCode(...b.subarray(i, i + 8192)); return btoa(s); };
  const logo = async () => { const i = new Image(); i.src = "/mark.webp"; await i.decode(); const c = document.createElement("canvas"); c.width = i.naturalWidth; c.height = i.naturalHeight; const x = c.getContext("2d"); x.fillStyle = "#fff"; x.fillRect(0, 0, c.width, c.height); x.drawImage(i, 0, 0); return { data: c.toDataURL("image/jpeg", .95), ratio: c.height / c.width }; };
  return Promise.all([font("/pdf-regular.ttf"), font("/pdf-bold.ttf"), logo(), script]).then(([regular, bold, logo]) => ({ regular, bold, logo }));
}

const MM = 25.4 / 72;
class Pdf {
  constructor(res, orientation, title) {
    const d = this.doc = new jspdf.jsPDF({ orientation, unit: "mm", format: "a4", compress: true });
    d.addFileToVFS("r.ttf", res.regular); d.addFont("r.ttf", "Archivo", "normal");
    d.addFileToVFS("b.ttf", res.bold); d.addFont("b.ttf", "Archivo", "bold");
    d.setLanguage("de");
    d.setProperties({ title, creator: "MeshCore Hub", author: S.meta.settings.name });
    this.W = d.internal.pageSize.getWidth(); this.H = d.internal.pageSize.getHeight();
    this.logo = res.logo; this.width = new Map(); this.images = new Map();
    this.canvas = document.createElement("canvas").getContext("2d", { willReadFrequently: false });
    let ink = look()[0];
    for (let i = 0; i < 60 && contrast(ink, "#ffffff") < 4.6; i++) ink = mix(ink, "#000000", .93);
    this.ink = ink; this.tint = mix(look()[0], "#ffffff", .09);
    this.style(10);
  }
  style(size, bold = false, color = "#141a18") {
    this.size = size; this.bold = bold; this.color = color;
    this.doc.setFont("Archivo", bold ? "bold" : "normal"); this.doc.setFontSize(size); this.doc.setTextColor(color);
    this.glyphs = this.doc.getFont().metadata;
  }
  known(g) { for (const c of g) if (!this.glyphs.characterToGlyph(c.codePointAt(0))) return false; return true; }
  // The embedded font covers Latin scripts. Emoji and everything else is drawn by the browser and placed as a picture.
  runs(t) {
    if (this.known(t)) return [{ t, font: true }];
    const out = [];
    for (const { segment: g } of new Intl.Segmenter("de", { granularity: "grapheme" }).segment(t)) {
      const font = this.known(g), l = out[out.length - 1];
      if (l && l.font === font) l.t += g; else out.push({ t: g, font });
    }
    return out;
  }
  css(px) { return (this.bold ? "bold " : "") + px + 'px "Segoe UI", "Segoe UI Emoji", "Noto Color Emoji", sans-serif'; }
  measure(t) {
    if (!t) return 0;
    const k = (this.bold ? "b" : "r") + t;
    let w = this.width.get(k);
    if (w === undefined) {
      w = 0;
      for (const r of this.runs(t)) {
        if (r.font) w += this.doc.getTextWidth(r.t) / this.size;
        else { this.canvas.font = this.css(100); w += this.canvas.measureText(r.t).width / 100 * MM; }
      }
      this.width.set(k, w);
    }
    return w * this.size;
  }
  wrap(text, max) {
    const lines = [];
    for (const part of String(text).replace(/\r\n?/g, "\n").replace(/\t/g, "    ").replace(/[\u0000-\u0009\u000b-\u001f\u007f]/g, "").split("\n")) {
      let line = "";
      for (const word of part.match(/\s+|[^\s]+/g) || [""]) {
        if (this.measure(line + word) <= max) { line += word; continue; }
        if (/^\s/.test(word)) continue;
        if (line.trim()) { lines.push(line.trimEnd()); line = ""; }
        if (this.measure(word) <= max) { line = word; continue; }
        for (const { segment: g } of new Intl.Segmenter("de", { granularity: "grapheme" }).segment(word)) {
          if (line && this.measure(line + g) > max) { lines.push(line); line = ""; }
          line += g;
        }
      }
      lines.push(line.trimEnd());
    }
    return lines;
  }
  text(t, x, y) {        // y is the baseline
    for (const r of this.runs(t)) {
      if (r.font) this.doc.text(r.t, x, y); else this.picture(r.t, x, y);
      x += this.measure(r.t);
    }
  }
  picture(t, x, y) {
    const key = [t, this.bold, this.color].join("|"), px = 64;
    let img = this.images.get(key);
    if (!img) {
      const c = document.createElement("canvas"), g = c.getContext("2d");
      g.font = this.css(px);
      const w = Math.min(8000, Math.ceil(g.measureText(t).width));
      c.width = Math.max(1, w); c.height = Math.ceil(px * 1.5);
      g.font = this.css(px); g.fillStyle = this.color; g.textBaseline = "alphabetic";
      g.fillText(t, 0, px * 1.1);
      img = { data: c.toDataURL("image/png"), w: c.width / px, alias: "i" + this.images.size };
      this.images.set(key, img);
    }
    const em = this.size * MM;
    this.doc.addImage(img.data, "PNG", x, y - 1.1 * em, img.w * em, 1.5 * em, img.alias, "FAST");
  }
  get leading() { return this.size * MM * 1.32; }
  paragraph(t, x, y, max) { for (const l of this.wrap(t, max)) { this.text(l, x, y); y += this.leading; } return y; }
  head(title, sub, M) {
    const lw = 34, lh = lw * this.logo.ratio;
    this.doc.addImage(this.logo.data, "JPEG", this.W - M - lw, M - 3, lw, lh, "logo", "FAST");
    this.style(20, true); this.text(title, M, M + 5);
    this.style(9.5, false, "#46534d");
    let y = M + 11.5;
    for (const s of sub) y = this.paragraph(s, M, y, this.W - 2 * M - lw - 6);
    return Math.max(y, M + lh);
  }
  finish(file, M) {
    const n = this.doc.getNumberOfPages();
    this.style(8, false, "#46534d");
    for (let i = 1; i <= n; i++) {
      this.doc.setPage(i);
      const p = "Seite " + i + " von " + n;
      this.text("Erstellt mit MeshCore Hub", M, this.H - 7);
      this.text(p, this.W - M - this.measure(p), this.H - 7);
    }
    download(this.doc.output("blob"), file);
  }
}

function created() { const t = Date.now() / 1000; return "Knoten " + S.meta.settings.name + ", erstellt am " + fullDate(t) + " um " + fullTime(t).slice(0, 5) + " Uhr"; }

async function exportListPdf(list, info) {
  const M = 12, pdf = new Pdf(await (pdfReady ||= loadPdf()), "landscape", "Funkbuch"), d = pdf.doc;
  const cols = [["Zeit", 21], ["Station", 42], ["Kanal", 36], ["Nachricht", 87], ["Weg", 33], ["Empfang", 20], ["Weitergeleitet", 34]], P = 1.6, bottom = pdf.H - 14;
  let y = pdf.head("Funkbuch", [created(), ...info], M) + 3;
  const header = () => {
    pdf.style(9, true);
    let x = M;
    for (const [t, w] of cols) { pdf.text(t, x + P, y + 3.6); x += w; }
    d.setDrawColor(pdf.ink); d.setLineWidth(.5); d.line(M, y + 5.6, pdf.W - M, y + 5.6);
    y += 5.6;
  };
  const page = () => { d.addPage(); y = M; header(); };
  header();
  pdf.style(9);
  const lh = pdf.leading, most = Math.floor((bottom - M - 5.6 - 2 * P) / lh);
  for (let i = 0; i < list.length; i++) {
    if (i % 100 === 99) await new Promise(r => setTimeout(r));      // keep the window responsive
    const m = list[i], alias = m.out ? "" : person(m) || "", red = "#a32417", soft = "#46534d";
    const cell = (parts, w) => parts.flatMap(([t, bold, color]) => { pdf.style(9, bold, color); return pdf.wrap(t, w - 2 * P).map(l => [l, bold, color]); });
    const cells = [[[fullDate(m.time)], [fullTime(m.time), false, soft]], alias ? [[alias, true], [stationName(m), false, soft]] : [[stationName(m), true]], [[convText(m)]], [[m.text]],
      [[m.out ? OUT[m.status] : viaText(m), false, m.status === "failed" ? red : undefined]], [[m.out ? "" : signal(m, m.link)]], fwdLines(m).map(([t, c]) => [t, false, c === "err" ? red : undefined])].map((c, k) => cell(c, cols[k][1]));
    let from = 0, n = Math.max(1, ...cells.map(c => c.length));
    while (from < n) {
      let fit = Math.floor((bottom - y - 2 * P) / lh);
      if (fit < 1 || (n - from > fit && n - from <= most)) { page(); fit = most; }      // longer than a page: split
      const take = Math.min(fit, n - from), H = take * lh + 2 * P;
      if (m.out) { d.setFillColor(pdf.tint); d.rect(M, y, pdf.W - 2 * M, H, "F"); }
      let x = M;
      cells.forEach((c, k) => { c.slice(from, from + take).forEach(([t, bold, color], j) => { pdf.style(9, bold, color); pdf.text(t, x + P, y + P + 3.1 + j * lh); }); x += cols[k][1]; });
      y += H; from += take;
      d.setDrawColor("#d3dad6"); d.setLineWidth(.2); d.line(M, y, pdf.W - M, y);
    }
  }
  pdf.finish("Funkbuch_" + fileStamp() + ".pdf", M);
}

function messageDetails(m) {
  const rows = [], row = (a, b) => { if (b !== undefined && b !== "" && (!Array.isArray(b) || b.length)) rows.push([a, Array.isArray(b) ? b : [b]]); }, channel = isCh(m.conv), me = S.meta.settings.name;
  const when = t => fullDate(t) + ", " + fullTime(t) + " Uhr", alias = m.out ? "" : person(m);
  row("Nummer", String(m.id));
  row("Richtung", m.out ? "gesendet" : "empfangen");
  row("Absender", stationName(m));
  row("Anzeigename", alias);
  row(channel ? "Kanal" : "Kontakt", channel ? name(m.conv) || "Entfernter Kanal" : label(m.conv) || "Entfernter Kontakt");
  if (!channel) row("Öffentlicher Schlüssel des Kontakts", m.conv.slice(2));
  else if (!m.out) { const c = S.meta.contacts.filter(x => x.name === m.sender); if (c.length === 1) row("Gleichnamiger Kontakt", c[0].conv.slice(2)); }
  row(m.out ? "Gesendet" : "Empfangen", when(m.time));
  if (!m.out) row("Uhr des Absenders", when(m.sender_time));
  if (m.out) row("Status", OUT[m.status]);
  if (!m.out) {
    row("Weg", viaText(m));
    const list = path => [m.sender || "Absender", ...path.map(withId), me + " (dieser Knoten)"].map((t, i) => (i + 1) + ". " + t);
    if (m.hops >= 0) row("Stationen", list(m.path || []));
    else {
      const k = !channel && find(m.conv)?.heard;
      row("Stationen", ["Nicht erkennbar, die Nachricht kam auf einem festgelegten Weg."]);
      if (k) row("Zuletzt bekannter Weg", [when(k.time), ...list(k.path)]);
    }
    row("Verbindung", linkName(m.link));
    if (m.snr !== undefined) row("Empfang", "SNR " + de(m.snr, 2) + " dB, RSSI " + de(m.rssi, 0) + " dBm" + (m.hops > 0 ? " (letzte Strecke)" : ""));
  }
  row("Weitergeleitet", (m.fwd || []).map(forwardText));
  return rows;
}

async function exportMessagePdf(m) {
  const M = 20, L = 40, pdf = new Pdf(await (pdfReady ||= loadPdf()), "portrait", "Nachricht " + m.id), d = pdf.doc, W = pdf.W - 2 * M, bottom = pdf.H - 16;
  let y = pdf.head(m.out ? "Gesendete Nachricht" : "Empfangene Nachricht", [created()], M) + 6;
  const need = n => { if (y + n > bottom) { d.addPage(); y = M; } };
  pdf.style(13);
  const strip = () => { d.setFillColor(pdf.tint); d.rect(M, y, W, 3.1, "F"); y += 3; };
  strip();
  for (const l of pdf.wrap(m.text, W - 10)) {
    need(pdf.leading + 6);
    d.setFillColor(pdf.tint); d.rect(M, y, W, pdf.leading + .1, "F");
    pdf.text(l, M + 5, y + 4.6);
    y += pdf.leading;
  }
  strip();
  y += 8;
  for (const [a, values] of messageDetails(m)) {
    pdf.style(10);
    const lines = values.flatMap(v => pdf.wrap(v, W - L));
    lines.forEach((l, i) => {
      need(pdf.leading + 3);
      if (!i) { d.setDrawColor("#d3dad6"); d.setLineWidth(.2); d.line(M, y, pdf.W - M, y); y += 2; pdf.style(10, true); pdf.wrap(a, L - 4).forEach((t, k) => pdf.text(t, M, y + 3.6 + k * pdf.leading)); pdf.style(10); }
      pdf.text(l, M + L, y + 3.6);
      y += pdf.leading;
    });
    pdf.style(10, true);
    y += Math.max(0, pdf.wrap(a, L - 4).length - lines.length) * pdf.leading + 2;
  }
  if (!m.out && isCh(m.conv)) { need(14); y += 5; pdf.style(9, false, "#46534d"); pdf.paragraph("Absendernamen in Kanälen sind frei wählbar und nicht geprüft.", M, y, W); }
  pdf.finish("Funkbuch_" + fileStamp() + "_Nachricht-" + m.id + ".pdf", M);
}
