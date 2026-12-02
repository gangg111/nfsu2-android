<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.it.md">Italiano</a> ·
<a href="README.nl.md">Nederlands</a> ·
<a href="README.sv.md">Svenska</a> ·
<b>Dansk</b> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 til Android

En indbygget Android-port af Need for Speed Underground 2, bygget ud fra dit eget eksemplar af pc-spillet.
`SPEED2.EXE` (version 1.2) bliver statisk genkompileret til C, så spillet kører som indbygget ARM64-kode,
med Direct3D 9 oversat til Vulkan gennem DXVK. Ingen emulator, ingen JIT.

Dette repository er en fork af [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
som stod for genkompileringen og Android-runtimen. Oven på det tilføjer denne fork et omarbejdet touch-overlay
og en builder til Windows, der laver din spilmappe om til en APK, du kan installere.

Der er ingen spilfiler nogen steder her, og der bliver heller ikke hentet nogen. Du skal have dit eget eksemplar af spillet.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builderen

Builderen er ét enkelt Windows-program. Den henter de værktøjer, den har brug for (Android SDK, JDK, Git),
oversætter din `SPEED2.EXE`, kompilerer porten og signerer APK'en med din egen nøgle.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Hent `NFSU2-Android-Builder.exe` fra [Releases](https://github.com/gangg111/nfsu2-android/releases) (tags `builder-vX.Y.Z`).
2. **Spilmappe**: mappen med NFS Underground 2 og `SPEED2.EXE` version 1.2. Andre versioner bliver afvist.
3. **Arbejdsmappe**: her ender værktøjerne og bygget. Det første byg kræver omkring 8 GB ledig plads, de næste omkring 3 GB.
4. **Spildata i APK**:
   * **Nej** (standard): en lille APK med kun porten. Spilfilerne kopierer du selv til `nfsu2` i telefonens
     interne lager. Det er også det rigtige valg til opdateringer: en APK uden data installeres oven på ethvert
     tidligere byg og beholder de filer, der allerede ligger på telefonen.
   * **Ja**: spilfilerne kommer med i APK'en og kopieres til telefonen ved første start.
     APK'en bliver så lige så stor som spillet.
5. **Signeringsnøgle**: oprettes ved det første byg og gemmes i `Documents\NFSU2 Android`. Gem en kopi (rækken
   tilbyder en sikkerhedskopi). Android installerer kun en opdatering, der er signeret med samme nøgle, så mister du nøglen,
   skal spillet afinstalleres før næste installation.
6. **Ikon**: portens ikon eller din egen PNG.
7. **Diagnostik**: et byg, der skriver en detaljeret log til `Download/NFSU2` på telefonen, til fejlrapporter.

Tryk på **Byg**. APK'en gemmes i `Documents\NFSU2 Android`. Ved start tjekker builderen, om der er en nyere version
af den selv.

### På telefonen

* Android 10 eller nyere, 64-bit (arm64-v8a), Vulkan 1.1 eller nyere.
* Ved første start beder spillet om adgang til alle filer: det læser spillet fra `nfsu2` i det interne lager
  og gemmer dine gemte spil der, så de overlever en geninstallation af appen.

### Touchstyring

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Speeder og bremse: glid forbi toppen af speederen for nitro, med en flamme på pedalen, mens den brænder.
* En gearstang, der dukker op med manuelt gear og i dragløb: den øverste halvdel skifter op, den nederste ned.
* Tryk på spillets egen HUD: minikortet åbner verdenskortet, indgangsikonet fører dig ind på stedet, kuverten åbner beskeder.
* I menuerne virker venstrepilen hos bilforhandlerne og i andre lister ved berøring.
* En layouteditor: flyt hver knap, sæt størrelsen præcist på pixlen, skjul det, du ikke bruger, og gem
  layouts med navn. Stilarterne Klassisk, Xbox og PlayStation.

### Byg selv

Builderen kører de samme trin som scripts i dette repository: `scripts/` forbereder og oversætter
`SPEED2.EXE`, `android/` er et Gradle-projekt (`gradlew assembleRelease`). Se
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) for detaljerne om porten, og `builder/` for builderens egen
kildekode (`cmake -S builder -B builder/build -A x64`, derefter `cmake --build builder/build --config Release`).

### Tak til

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): genkompileringen, Android-runtimen og launcheren.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): den statiske genkompiler, brugt med patchene i `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 på Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): egne GPU-drivere på Adreno.
* Skrifttypen Barlow Condensed (SIL Open Font License).

### Juridisk

Need for Speed, Underground og alle tilhørende navne og materialer tilhører Electronic Arts Inc. Dette er et
uofficielt, ikke-kommercielt projekt for folk, der ejer spillet. Det indeholder ingen programfiler, musik, videoer eller
modeller fra spillet; builderen virker kun med et eksemplar, som du selv leverer. Koden, der er skrevet til dette projekt,
udgives under MIT-licensen, tredjepartskomponenterne beholder deres egne licenser.
