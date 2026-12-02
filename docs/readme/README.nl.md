<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.it.md">Italiano</a> ·
<b>Nederlands</b> ·
<a href="README.sv.md">Svenska</a> ·
<a href="README.da.md">Dansk</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 voor Android

Een native Android-port van Need for Speed Underground 2, gebouwd uit je eigen exemplaar van de pc-game.
`SPEED2.EXE` (versie 1.2) wordt statisch gehercompileerd naar C, zodat het spel als native ARM64-code draait,
met Direct3D 9 via DXVK vertaald naar Vulkan. Geen emulator, geen JIT.

Deze repository is een fork van [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
dat de hercompilatie en de Android-runtime heeft gemaakt. Deze fork voegt daar een vernieuwde touch-overlay aan toe
en een Windows-builder die je spelmap omzet in een installeerbare APK.

Er staan hier nergens spelbestanden en er worden er ook geen gedownload. Je hebt je eigen exemplaar van het spel nodig.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

De builder is één Windows-programma. Hij downloadt de tools die hij nodig heeft (Android SDK, JDK, Git),
vertaalt je `SPEED2.EXE`, compileert de port en ondertekent de APK met je eigen sleutel.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Download `NFSU2-Android-Builder.exe` van [Releases](https://github.com/gangg111/nfsu2-android/releases) (tags `builder-vX.Y.Z`).
2. **Spelmap**: de map van NFS Underground 2 met `SPEED2.EXE` versie 1.2. Andere versies worden geweigerd.
3. **Werkmap**: hier komen de tools en de build terecht. De eerste build heeft ongeveer 8 GB vrije ruimte nodig, latere builds ongeveer 3 GB.
4. **Speldata in APK**:
   * **Nee** (standaard): een kleine APK met alleen de port. De spelbestanden kopieer je zelf naar `nfsu2` in het
     interne geheugen van de telefoon. Dit is ook de juiste keuze voor updates: een APK zonder data installeert
     over elke eerdere build heen en laat de bestanden die al op de telefoon staan met rust.
   * **Ja**: de spelbestanden gaan in de APK en worden bij de eerste start naar de telefoon gekopieerd.
     De APK is dan net zo groot als het spel.
5. **Ondertekeningssleutel**: wordt bij de eerste build aangemaakt en bewaard in `Documents\NFSU2 Android`. Bewaar een kopie (de rij
   biedt een back-up aan). Android installeert alleen een update die met dezelfde sleutel is ondertekend, dus wie de sleutel kwijtraakt,
   moet het spel verwijderen voor de volgende installatie.
6. **Pictogram**: het pictogram van de port of een eigen PNG.
7. **Diagnose**: een build die een uitgebreid log schrijft naar `Download/NFSU2` op de telefoon, voor bugmeldingen.

Druk op **Bouwen**. De APK wordt opgeslagen in `Documents\NFSU2 Android`. Bij het starten kijkt de builder of er een
nieuwere versie van hemzelf is.

### Op de telefoon

* Android 10 of nieuwer, 64-bit (arm64-v8a), Vulkan 1.1 of nieuwer.
* Bij de eerste start vraagt het spel toegang tot alle bestanden: het leest het spel uit `nfsu2` in het interne
  geheugen en bewaart daar ook de saves, zodat die een herinstallatie van de app overleven.

### Touchbediening

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Gas- en rempedaal: schuif voorbij de bovenkant van het gaspedaal voor nitro, met een vlam op het pedaal zolang die brandt.
* Een versnellingspook die verschijnt met de handbak en in dragraces: de bovenste helft schakelt op, de onderste helft terug.
* Tikken op de eigen HUD van het spel: de minimap opent de wereldkaart, het instapicoon brengt je naar binnen, de envelop opent berichten.
* In menu's werkt de linkerpijl van de autodealers en andere lijsten met aanraking.
* Een lay-outeditor: verplaats elke knop, stel de grootte op de pixel nauwkeurig in, verberg wat je niet gebruikt en sla
  lay-outs op onder een naam. Stijlen Klassiek, Xbox en PlayStation.

### Zelf bouwen

De builder doorloopt dezelfde stappen als de scripts in deze repository: `scripts/` bereidt `SPEED2.EXE` voor
en vertaalt het, `android/` is een Gradle-project (`gradlew assembleRelease`). Zie
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) voor de details van de port, en `builder/` voor de broncode van de builder zelf
(`cmake -S builder -B builder/build -A x64`, daarna `cmake --build builder/build --config Release`).

### Met dank aan

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): de hercompilatie, de Android-runtime en de launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): de statische hercompiler, gebruikt met de patches in `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 op Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): eigen GPU-drivers op Adreno.
* Lettertype Barlow Condensed (SIL Open Font License).

### Juridisch

Need for Speed, Underground en alle bijbehorende namen en materialen zijn eigendom van Electronic Arts Inc. Dit is een
onofficieel, niet-commercieel project voor bezitters van het spel. Het bevat geen uitvoerbare bestanden, muziek, video's of
modellen van het spel; de builder werkt alleen met een exemplaar dat jij aanlevert. De code die voor dit project is geschreven,
valt onder de MIT-licentie, de onderdelen van derden houden hun eigen licenties.
