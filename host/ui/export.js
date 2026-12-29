"use strict";
// Export of the radio log (PDF, CSV) and the packet monitor (CSV, Excel). Loaded on first use, works without internet.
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

// ---- Packet monitor ----
const PKT = [["Datum", 12], ["Uhrzeit", 11], ["Richtung", 13], ["Verbindung", 14], ["Typ", 13], ["Art", 12], ["Repeater", 11], ["Byte", 8], ["SNR (dB)", 11], ["RSSI (dBm)", 13]];
const pktRow = k => [DIR[k.dir], k.link ? linkName(k.link) : "", k.type, k.route, k.hops, k.len, k.snr, k.rssi];
const allPackets = async () => (await api("packets?all=1")).packets;
async function exportPacketsCsv() { saveCsv([PKT.map(c => c[0]), ...(await allPackets()).map(k => [fullDate(k.time), fullTime(k.time), ...pktRow(k)])], "Paketmonitor_"); }
async function exportPacketsXlsx() {
  const rows = (await allPackets()).map(k => { const s = k.time - new Date(k.time * 1000).getTimezoneOffset() * 60, day = Math.floor(s / 86400); return [{ v: day + 25569, s: 2 }, { v: (s - day * 86400) / 86400, s: 3 }, ...pktRow(k)]; });
  download(xlsx("Paketmonitor", PKT, rows), "Paketmonitor_" + fileStamp() + ".xlsx");
}

// ---- Excel: one sheet with a fixed header row and filters. An .xlsx file is a ZIP archive of XML files. ----
function xlsx(title, cols, rows) {
  const esc = t => String(t).replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\ufffe\uffff]/g, "").replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
  const ref = (c, r) => String.fromCharCode(65 + c) + r, last = ref(cols.length - 1, rows.length + 1);       // up to 26 columns
  const text = (t, at, s) => `<c r="${at}"${s ? ` s="${s}"` : ""} t="inlineStr"><is><t xml:space="preserve">${esc(t)}</t></is></c>`;
  const cell = (v, at) => v === undefined || v === null || v === "" ? "" : typeof v === "number" ? `<c r="${at}"><v>${v}</v></c>` : typeof v === "object" ? `<c r="${at}" s="${v.s}"><v>${v.v}</v></c>` : text(v, at);
  const X = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n', M = "http://schemas.openxmlformats.org/spreadsheetml/2006/main", O = "http://schemas.openxmlformats.org/officeDocument/2006/relationships", R = "http://schemas.openxmlformats.org/package/2006/relationships", T = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
  return zip([
    ["[Content_Types].xml", X + `<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="${T}sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="${T}worksheet+xml"/><Override PartName="/xl/styles.xml" ContentType="${T}styles+xml"/></Types>`],
    ["_rels/.rels", X + `<Relationships xmlns="${R}"><Relationship Id="rId1" Type="${O}/officeDocument" Target="xl/workbook.xml"/></Relationships>`],
    ["xl/workbook.xml", X + `<workbook xmlns="${M}" xmlns:r="${O}"><sheets><sheet name="${esc(title)}" sheetId="1" r:id="rId1"/></sheets><definedNames><definedName name="_xlnm._FilterDatabase" localSheetId="0" hidden="1">${esc(title)}!$A$1:$${last[0]}$${rows.length + 1}</definedName><definedName name="_xlnm.Print_Titles" localSheetId="0">${esc(title)}!$1:$1</definedName></definedNames></workbook>`],
    ["xl/_rels/workbook.xml.rels", X + `<Relationships xmlns="${R}"><Relationship Id="rId1" Type="${O}/worksheet" Target="worksheets/sheet1.xml"/><Relationship Id="rId2" Type="${O}/styles" Target="styles.xml"/></Relationships>`],
    ["xl/styles.xml", X + `<styleSheet xmlns="${M}"><numFmts count="2"><numFmt numFmtId="164" formatCode="dd\\.mm\\.yyyy"/><numFmt numFmtId="165" formatCode="hh:mm:ss"/></numFmts><fonts count="2"><font><sz val="11"/><name val="Calibri"/></font><font><b/><sz val="11"/><name val="Calibri"/></font></fonts><fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills><borders count="2"><border><left/><right/><top/><bottom/><diagonal/></border><border><left/><right/><top/><bottom style="medium"><color auto="1"/></bottom><diagonal/></border></borders><cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs><cellXfs count="4"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/><xf numFmtId="0" fontId="1" fillId="0" borderId="1" xfId="0" applyFont="1" applyBorder="1"/><xf numFmtId="164" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/><xf numFmtId="165" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/></cellXfs><cellStyles count="1"><cellStyle name="Standard" xfId="0" builtinId="0"/></cellStyles></styleSheet>`],
    ["xl/worksheets/sheet1.xml", X + `<worksheet xmlns="${M}"><dimension ref="A1:${last}"/><sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/><selection pane="bottomLeft" activeCell="A2" sqref="A2"/></sheetView></sheetViews><cols>${cols.map((c, i) => `<col min="${i + 1}" max="${i + 1}" width="${c[1]}" customWidth="1"/>`).join("")}</cols><sheetData><row r="1">${cols.map((c, i) => text(c[0], ref(i, 1), 1)).join("")}</row>${rows.map((r, j) => `<row r="${j + 2}">${r.map((v, i) => cell(v, ref(i, j + 2))).join("")}</row>`).join("")}</sheetData><autoFilter ref="A1:${last}"/><pageSetup paperSize="9" orientation="landscape"/></worksheet>`],
  ]);
}
// Uncompressed ZIP archive
function zip(files) {
  const table = Array.from({ length: 256 }, (_, n) => { for (let i = 0; i < 8; i++) n = n & 1 ? 0xEDB88320 ^ n >>> 1 : n >>> 1; return n >>> 0; });
  const crc = b => { let c = ~0; for (const x of b) c = table[(c ^ x) & 255] ^ c >>> 8; return ~c >>> 0; };
  const d = new Date(), date = d.getFullYear() - 1980 << 9 | d.getMonth() + 1 << 5 | d.getDate(), clock = d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1;
  const record = (sig, f) => { const b = new DataView(new ArrayBuffer(4 + f.reduce((n, x) => n + x[1], 0))); b.setUint32(0, sig, true); let o = 4; for (const [v, n] of f) { n === 4 ? b.setUint32(o, v, true) : b.setUint16(o, v, true); o += n; } return b; };
  const body = [], dir = [], size = l => l.reduce((n, x) => n + x.byteLength, 0), utf8 = new TextEncoder();
  for (const [file, text] of files) {
    const n = utf8.encode(file), b = utf8.encode(text), at = size(body), same = [[20, 2], [0, 2], [0, 2], [clock, 2], [date, 2], [crc(b), 4], [b.length, 4], [b.length, 4], [n.length, 2], [0, 2]];
    body.push(record(0x04034b50, same), n, b);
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
