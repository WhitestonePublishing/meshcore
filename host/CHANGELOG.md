# Versionshistorie

Neue Einträge legt `python host/tools/release.py` an. Die oberste Nummer ist die Programmversion.

## 1.12.0 (2027-01-02)
- Die Repeater lassen sich als Excel-Datei exportieren, mit allen bekannten Angaben zu Weg, Empfangsstärke, Konfiguration und Zustand und einem eigenen Blatt für die Teilstrecken.

## 1.11.0 (2027-01-02)
- Neue Seite „Repeater“: alle erreichbaren Repeater mit Konfiguration, Weg und Empfangsstärke.
- Repeater lassen sich abfragen, mit Administratorpasswort auch nach Funkeinstellungen und Sendeleistung. Das Programm liest nur und ändert nichts.
- „Nachbarn suchen“ findet Repeater in direkter Reichweite, auch bisher unbekannte.

## 1.10.0 (2027-01-01)
- Im LoRa-Funk lässt sich die Länge der Repeater-Kennungen im Weg einstellen (Default Path Hash Size): 1, 2 oder 3 Byte.

## 1.9.1 (2026-12-29)
- Der Dateiname des Programms enthält die Versionsnummer, zum Beispiel meshcore-hub-1.9.1.exe.

## 1.9.0 (2026-12-29)
- Die Kontaktliste lässt sich nach Name, Anzeigename, Art, zuletzt gehört, Weg und Empfang sortieren.
- Die Kontaktliste lässt sich nach Name, Anzeigename, Art, zuletzt gehört und Empfang filtern.

## 1.8.0 (2026-12-29)
- Der Export des Paketmonitors enthält alle Angaben zu jedem Paket: Weg, Beteiligte, Inhalt, Signatur, Position, Sendezeit und Rohdaten.
- Der Paketmonitor zeigt auch bei gesendeten Paketen die Verbindung.

## 1.7.0 (2026-12-29)
- Das Programm heißt jetzt „MeshCore Hub“. Vorhandene Daten werden beim ersten Start übernommen.
- Die Netzkarte lässt sich vergrößern und verschieben.
- Der Paketmonitor lässt sich als CSV- und Excel-Datei exportieren und merkt sich dafür die letzten 10.000 Pakete.
- Die Hilfe zeigt Programmversion und Versionshistorie.

## 1.6.0 (2026-12-29)
- Schalter in den Einstellungen, der den Standby des PCs verhindert.

## 1.5.0 (2026-12-29)
- Funkbuch nach Zeit, Station, Kanal und Weg sortieren und filtern.
- Funkbuch als PDF oder CSV exportieren, einzelne Nachrichten als PDF.

## 1.4.0 (2026-12-28)
- Netzkarte baut sich animiert auf, mit Zeitraum „den letzten 4 Stunden“ und Knopf „Aktualisieren“.
- Kontakte mit ihrem öffentlichen Schlüssel hinzufügen.
- Eigene Position auf einer Karte festlegen und auf Wunsch übertragen.

## 1.3.1 (2026-12-28)
- Weitergeleitete Mails nennen die Stationen, über die eine Nachricht kam.

## 1.3.0 (2026-12-28)
- Eigene Empfängeradressen für jede Mail-Weiterleitung, auch mehrere.
- Mailpostfach in die Einstellungen verschoben.

## 1.2.0 (2026-12-28)
- Wortteile in Namen auf der Netzkarte weglassen.
- Eigene Anzeigenamen für Kontakte.

## 1.1.0 (2026-12-28)
- Neue Oberfläche mit Funkbuch, Netzkarte, Akzentfarben und Hilfe.

## 1.0.0 (2026-12-28)
- Erste Version: PC als MeshCore-Knoten über LoRa-Modem und Netzwerk, Weiterleitungen in Kanäle, an Webadressen und per Mail.
