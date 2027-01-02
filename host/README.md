# MeshCore Hub für Windows

MeshCore Hub macht den PC zu einem vollwertigen MeshCore-Teilnehmer. Der Original-Kern aus `../src` läuft unverändert
im Programm. Statt eines Funkchips nutzt er austauschbare Verbindungen:

- **Netzwerk:** Nodes im selben LAN finden sich per UDP-Multicast. Feste Gegenstellen sind zum Beispiel über VPN möglich.
- **LoRa:** Ein Gerät mit KISS-Modem-Firmware am USB-Anschluss, etwa der Seeed Wio Tracker L1 (Pro).

Die Oberfläche besteht aus dem Funkbuch (alle Nachrichten in einer Tabelle), einer Netzkarte, Weiterleitungen, Kanälen und
Kontakten, Repeatern, Paketmonitor, Einstellungen und einer Hilfe, die alle Funktionen erklärt. Akzentfarbe und helle oder dunkle
Darstellung sind einstellbar.

## Starten

`meshcore-hub-X.Y.Z.exe` starten (X.Y.Z ist die Programmversion). Die Oberfläche öffnet sich unter <http://127.0.0.1:8095/>. Das Konsolenfenster muss offen
bleiben; wird es geschlossen, endet das Programm.

| Option | Bedeutung |
|---|---|
| `--port 8095` | Port der Oberfläche |
| `--data ORDNER` | Datenordner, Standard ist `%APPDATA%\MeshCore Hub` (bis 1.6 `MeshCore Node`, wird übernommen) |
| `--no-browser` | Oberfläche nicht automatisch öffnen |

Ein zweiter Node auf demselben PC braucht einen eigenen Port und einen eigenen Datenordner:
`meshcore-hub-X.Y.Z.exe --port 8096 --data C:\Temp\node2`

Im Datenordner liegt `identity.json` mit dem **privaten Schlüssel** des Knotens. Diese Datei sichern und nie weitergeben.
Schlüssel und Nachrichtenverlauf sind dort nicht verschlüsselt.

## Wio Tracker L1 als Funkmodem

Die Modem-Firmware ersetzt die bisherige Firmware. Das Gerät arbeitet danach nur noch als Modem für den PC, nicht mehr
mit der Handy-App. Vorher Kontakte, Kanäle und Identität in der App sichern.

1. Firmware bauen: `pio run -e WioTrackerL1_kiss_modem -t create_uf2`, oder die `.uf2` aus dem GitHub-Workflow „MeshCore Hub“ laden.
2. Antenne anschließen. Nie ohne Antenne senden.
3. Reset zweimal kurz hintereinander drücken. Ein USB-Laufwerk erscheint.
4. Die `.uf2`-Datei auf das Laufwerk kopieren. Das Gerät startet neu.
5. In der Oberfläche unter „Verbindungen und Einstellungen“ den Anschluss wählen und „Funkmodem verwenden“ einschalten.

Zurück zur normalen Firmware geht es über <https://meshcore.io/flasher>.

Voreingestellt sind 869,618 MHz, 62,5 kHz, SF8, CR8, 22 dBm und höchstens 10 % Sendezeit. Alle Geräte im Netz brauchen
dieselben Funkeinstellungen. Für die Einhaltung der örtlichen Funkregeln ist der Betreiber verantwortlich.

## Weiterleitungen

Die Tabelle „Wer bekommt was?“ verbindet Kanäle und Direktnachrichten mit Zielen. Intern ist jedes Häkchen eine Regel mit
Quelle, Ziel und optionalem Textfilter:

- **Kanal oder Kontakt:** Der Text wird mit `↪ Absender:` gekennzeichnet. Gekennzeichnete Nachrichten werden nicht erneut
  ins Netz weitergeleitet, so entstehen keine Schleifen. Das Limit liegt bei 6 Nachrichten pro Minute und Regel.
- **Webhook:** HTTP-POST als JSON oder als reiner Text, mit bis zu drei Versuchen.

```json
{"event":"message","type":"contact","conversation":"c:…","conversation_name":"Anna","sender":"Anna",
 "text":"Hallo","time":1798412345,"hops":0,"link":"LoRa"}
```

Unabhängig davon gibt „Als Repeater arbeiten“ fremde Pakete unverändert weiter und verbindet so LoRa und Netzwerk.

## Mail

Eine Weiterleitung kann an eine oder mehrere Mailadressen gehen, jeder Kanal also an andere Empfänger. Jede Adresse bekommt
eine eigene Mail mit Text, Kanal, Absendername, Zeiten, Signalwerten und allen durchlaufenen Stationen. Eigene Nachrichten werden nicht verschickt.
Das Postfach für den Versand steht unter „Einstellungen“.

- Der Versand läuft per SMTP mit SSL/TLS und Anmeldung, üblicherweise über Port 465. STARTTLS (Port 587) wird nicht unterstützt.
- Das Zertifikat des Mailservers muss gültig sein und zum eingetragenen Servernamen passen.
- Das Passwort wird unter Windows mit DPAPI verschlüsselt in `mail.json` gespeichert, gebunden an das Windows-Konto.
  Die lokale Schnittstelle gibt es nie heraus.
- Ist der Server nicht erreichbar, warten die Mails (bis zu 2000) und werden später verschickt, auch nach einem Neustart.
  Lehnt er die Anmeldung ab, hält der Versand an, bis das Postfach neu gespeichert wurde oder eine Testmail gelingt.
  Lehnt er nur eine Adresse ab, betrifft das nur diese.
- Bis Version 1.2 gab es eine gemeinsame Empfängeradresse. Sie wird beim ersten Start in Weiterleitungen umgewandelt.

Eine Datei `mail-voreinstellung.json` neben der `.exe` füllt die Felder beim ersten Start vor. Sie gehört nicht ins
Repository und enthält kein Passwort:

```json
{"host":"mail.example.org","port":465,"user":"funk@example.org","from":"funk@example.org"}
```

## Lokale Schnittstelle

Programme auf demselben PC können Nachrichten senden. Der Server ist nur über `127.0.0.1` erreichbar und verlangt `application/json`.

```powershell
Invoke-RestMethod http://127.0.0.1:8095/api/send -Method Post -ContentType "application/json; charset=utf-8" -Body '{"to":"Public","text":"Hallo"}'
```

`to` ist ein eindeutiger Name oder die Kennung aus `GET /api/updates?since=0` (`c:…` für Kontakte, `ch:…` für Kanäle).

## Bauen

Unter Windows mit CMake und MinGW-w64 (zum Beispiel aus [MSYS2](https://www.msys2.org) oder [WinLibs](https://winlibs.com)):

```
cmake -S host -B build -G "MinGW Makefiles"
cmake --build build --parallel
```

Unter Linux für Windows: `cmake -S host -B build -DCMAKE_TOOLCHAIN_FILE=$PWD/host/cmake/mingw-w64.cmake`

Tests: `python host/tests/integration.py build/meshcore-hub-X.Y.Z.exe` startet zwei Nodes und prüft sie gegeneinander.
Unter Linux läuft derselbe Test auch über zwei simulierte Funkmodems (`-DMESHCORE_TESTS=ON`), die den echten Firmware-Code benutzen.

## Version

Die Programmversion folgt dem Muster Major.Minor.Patch. Sie steht nur an einer Stelle: im obersten Eintrag von
[CHANGELOG.md](CHANGELOG.md). Programm, Dateieigenschaften und Hilfe übernehmen sie von dort. Weiterzählen und Historie schreiben:

```
python host/tools/release.py patch "Fehler im Export behoben"
python host/tools/release.py minor "Neue Funktion A" "Neue Funktion B"
python host/tools/release.py major "Grundlegende Änderung"
```

Der GitHub-Workflow schlägt fehl, wenn das Programm geändert, die Version aber nicht weitergezählt wurde.

Nach erfolgreichen Tests auf `main` veröffentlicht der Workflow jede neue Version als GitHub-Release `hub-vX.Y.Z`. Die Seite
<https://whitestone-publishing.com/meshcore-hub.html> übernimmt sie von dort automatisch.

## Aufbau

| Pfad | Inhalt |
|---|---|
| `shim/` | Minimaler Arduino-Ersatz für den PC |
| `src/HostRadio.cpp`, `LanLink.cpp`, `KissLink.cpp` | Verbindungen. Eine neue Verbindungsart erbt von `Link` in `Radio.h` |
| `src/HostMesh.*` | Anbindung an `BaseChatMesh` |
| `src/Node.*` | Einstellungen, Verlauf, Weiterleitungen, Schnittstelle |
| `src/Mailer.*`, `src/TlsSocket.*` | Mailversand über SMTP mit TLS |
| `ui/` | Oberfläche, Schrift, Logo und Symbol, werden in die `.exe` eingebettet |

## Updates aus dem Original übernehmen

```
git remote add upstream https://github.com/meshcore-dev/MeshCore.git
git fetch upstream
git merge upstream/main
```

Eigene Änderungen möglichst in `host/` halten, dann bleiben Konflikte selten.

## Funkbuch exportieren

Die Tabelle lässt sich nach Zeit, Station, Kanal und Weg filtern und sortieren. „Exportieren“ speichert genau diese Auswahl als
PDF oder CSV (Semikolon, UTF-8 mit BOM), einzelne Nachrichten gehen als PDF mit allen Angaben. Beides entsteht in der Oberfläche
(`ui/export.js`), ohne Internet. Emojis und nicht lateinische Schriften stehen im PDF als Bild und sind dort nicht durchsuchbar.

## Kennung je Repeater (Default Path Hash Size)

`lora.path_hash_size` (1, 2 oder 3, Standard 1) entspricht `path.hash.mode` 0 bis 2 der Firmware und gilt für alle selbst
gesendeten Flood-Pakete. Repeater mit Firmware vor 1.14 leiten nur 1 Byte weiter, siehe [docs/faq.md](../docs/faq.md).

## Paketmonitor exportieren

Das Programm behält die letzten 10.000 Pakete seit dem Start im Speicher. „Exportieren“ speichert sie als CSV oder als
Excel-Datei mit echten Datums- und Zahlenwerten. `GET /api/packets?all=1` liefert sie als JSON.
Enthalten sind Rohdaten, Weg, Beteiligte, Signaturprüfung und, soweit der Schlüssel vorliegt, der entschlüsselte Inhalt.
Die Spalten stehen in `ui/export.js` (`PKT`).

## Netzkarte

Jeder Kontakt merkt sich, über welche Repeater er zuletzt gehört wurde. Pakete enthalten davon nur die ersten Bytes der
Schlüssel, meist eines. Die Karte ordnet sie bekannten Repeatern und Räumen zu, wenn das eindeutig ist. In großen Netzen
sind einzelne Fehlzuordnungen möglich. Unter „Namen kürzen“ lassen sich Wortteile wie `DE-HE-` angeben, die die Karte
weglässt (`hide_parts` in `config.json`). Eigene Anzeigenamen für Kontakte stehen dort unter `aliases`.

## Repeater

`src/Repeaters.*` sammelt, wie gut jeder Repeater gehört wird, und fragt ihn auf Wunsch ab: öffentliche Angaben (`ANON_REQ`), ein TRACE
hin und zurück für die Empfangswerte jeder Strecke, Anmeldung als Gast und, wenn der Repeater diesen Node als Administrator kennt,
die Einstellungen über `get …`. Es werden nie `set`-Befehle gesendet und keine Passwörter oder Schlüssel abgefragt. Die Ergebnisse
stehen in `repeaters.json`. Schnittstelle: `GET /api/repeaters`, `POST /api/repeaters/query` (`{"convs":["c:…"],"password":"…"}`),
`/search` und `/stop`.

„Exportieren“ schreibt alle Angaben in eine Excel-Datei mit den Blättern „Repeater“ und „Teilstrecken“. Die Spalten stehen in
`ui/export.js` (`REPCOLS`, `LEGCOLS`).

`python3 host/tests/repeaters.py build` prüft das unter Linux gegen die echte Repeater-Firmware (`repeater-sim`, `-DMESHCORE_TESTS=ON`).

## Standby

„Standby verhindern“ in den Einstellungen hält den PC über eine Windows-Energieanforderung wach, solange das Programm läuft.
`powercfg /requests` (als Administrator) zeigt sie an. Zuklappen, Netzschalter und manueller Standby wirken weiterhin.

## Position

Unter „Einstellungen“ lässt sich der Standort des Nodes festlegen, auf Wunsch gerundet. Er geht nur dann mit Ankündigungen und
im Kontakt-Link raus, wenn das eingeschaltet ist, und ist für alle lesbar. Die Auswahlkarte lädt Bilder von OpenStreetMap; ein
anderer Kartendienst lässt sich in `config.json` mit `tile_url` eintragen (`https://…/{z}/{x}/{y}.png`, danach neu starten).

## Noch nicht enthalten

Anmeldung an Raum-Servern, Ändern von Repeater-Einstellungen, Telemetrie.
