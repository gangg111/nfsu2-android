<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<b>Deutsch</b> ·
<a href="README.it.md">Italiano</a> ·
<a href="README.nl.md">Nederlands</a> ·
<a href="README.sv.md">Svenska</a> ·
<a href="README.da.md">Dansk</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 für Android

Eine native Android-Portierung von Need for Speed Underground 2, erstellt aus deiner eigenen Kopie des PC-Spiels.
`SPEED2.EXE` (Version 1.2) wird statisch nach C rekompiliert, das Spiel läuft also als nativer ARM64-Code,
und Direct3D 9 wird über DXVK in Vulkan übersetzt. Kein Emulator, kein JIT.

Dieses Repository ist ein Fork von [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
wo die Rekompilierung und die Android-Laufzeitumgebung entstanden sind. Dieser Fork ergänzt eine überarbeitete
Touch-Steuerung und ein Windows-Programm, das deinen Spielordner in ein installierbares APK verwandelt.

Hier sind keinerlei Spieldateien enthalten, und es werden auch keine heruntergeladen. Du brauchst deine eigene Kopie des Spiels.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

Der Builder ist ein einzelnes Windows-Programm. Er lädt die benötigten Werkzeuge herunter (Android SDK, JDK, Git),
übersetzt deine `SPEED2.EXE`, kompiliert die Portierung und signiert das APK mit deinem eigenen Schlüssel.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Lade `NFSU2-Android-Builder.exe` unter [Releases](https://github.com/gangg111/nfsu2-android/releases) herunter (Tags `builder-vX.Y.Z`).
2. **Spielordner**: der Ordner von NFS Underground 2 mit `SPEED2.EXE` in Version 1.2. Andere Versionen werden abgelehnt.
3. **Arbeitsordner**: hier landen die Werkzeuge und der Build. Der erste Build braucht etwa 8 GB freien Speicher, spätere etwa 3 GB.
4. **Spieldaten im APK**:
   * **Nein** (Standard): ein kleines APK nur mit der Portierung. Die Spieldateien kopierst du selbst nach `nfsu2`
     im internen Speicher des Handys. Das ist auch die richtige Wahl für Updates: Ein APK ohne Daten lässt sich
     über jeden früheren Build installieren und behält die Dateien, die schon auf dem Handy liegen.
   * **Ja**: Die Spieldateien kommen ins APK und werden beim ersten Start aufs Handy kopiert.
     Das APK ist dann so groß wie das Spiel.
5. **Signaturschlüssel**: wird beim ersten Build erzeugt und in `Documents\NFSU2 Android` abgelegt. Bewahre eine Kopie auf
   (die Zeile bietet eine Sicherung an). Android installiert ein Update nur, wenn es mit demselben Schlüssel signiert ist.
   Geht der Schlüssel verloren, musst du das Spiel vor der nächsten Installation deinstallieren.
6. **Symbol**: das Symbol der Portierung oder eine eigene PNG-Datei.
7. **Diagnose**: ein Build, der ein ausführliches Log nach `Download/NFSU2` auf dem Handy schreibt, für Fehlerberichte.

Drücke **Erstellen**. Das APK wird in `Documents\NFSU2 Android` gespeichert. Beim Start prüft der Builder, ob es eine
neuere Version von ihm selbst gibt.

### Auf dem Handy

* Android 10 oder neuer, 64 Bit (arm64-v8a), Vulkan 1.1 oder neuer.
* Beim ersten Start fragt das Spiel nach Zugriff auf alle Dateien: Es liest das Spiel aus `nfsu2` im internen
  Speicher und legt dort auch die Spielstände ab, sodass sie eine Neuinstallation der App überstehen.

### Touch-Steuerung

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Gas- und Bremspedal: Wische über die Oberkante des Gaspedals hinaus für Nitro; solange es brennt, zeigt das Pedal eine Flamme.
* Ein Schalthebel, der bei Handschaltung und in Drag-Rennen erscheint: Die obere Hälfte schaltet hoch, die untere runter.
* Tippen auf das HUD des Spiels selbst: Die Minikarte öffnet die Weltkarte, das Betreten-Symbol führt in den Ort, der Umschlag öffnet die Nachrichten.
* In Menüs funktioniert der linke Pfeil bei den Autohändlern und in anderen Listen per Touch.
* Ein Layout-Editor: Verschiebe jedes Bedienelement, stelle seine Größe pixelgenau ein, blende aus, was du nicht nutzt,
  und speichere benannte Layouts. Stile Classic, Xbox und PlayStation.

### Manuell bauen

Der Builder führt dieselben Schritte aus wie die Skripte in diesem Repository: `scripts/` bereitet
`SPEED2.EXE` vor und übersetzt sie, `android/` ist ein Gradle-Projekt (`gradlew assembleRelease`). Details zur
Portierung stehen in [docs/ANDROID_PORT.md](../ANDROID_PORT.md), der Quellcode des Builders selbst liegt in `builder/`
(`cmake -S builder -B builder/build -A x64`, danach `cmake --build builder/build --config Release`).

### Danksagung

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): die Rekompilierung, die Android-Laufzeitumgebung und der Launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): der statische Recompiler, verwendet mit den Patches aus `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 auf Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): eigene GPU-Treiber auf Adreno.
* Schriftart Barlow Condensed (SIL Open Font License).

### Rechtliches

Need for Speed, Underground sowie alle zugehörigen Namen und Materialien gehören Electronic Arts Inc. Dies ist ein
inoffizielles, nicht kommerzielles Projekt für Besitzer des Spiels. Es enthält keine Programmdateien, Musik, Videos
oder Modelle des Spiels; der Builder arbeitet nur mit einer Kopie, die du selbst bereitstellst. Der für dieses Projekt
geschriebene Code steht unter der MIT-Lizenz, Komponenten von Drittanbietern behalten ihre eigenen Lizenzen.
