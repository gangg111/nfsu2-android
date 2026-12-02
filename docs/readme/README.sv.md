<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.it.md">Italiano</a> ·
<a href="README.nl.md">Nederlands</a> ·
<b>Svenska</b> ·
<a href="README.da.md">Dansk</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 för Android

En inbyggd Android-port av Need for Speed Underground 2, byggd från ditt eget exemplar av PC-spelet.
`SPEED2.EXE` (version 1.2) kompileras statiskt om till C, så spelet körs som inbyggd ARM64-kod,
med Direct3D 9 översatt till Vulkan via DXVK. Ingen emulator, ingen JIT.

Det här förrådet är en fork av [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
som gjorde omkompileringen och Android-körmiljön. Den här forken lägger till ett omarbetat pekskärmsöverlägg
och en byggare för Windows som gör om din spelmapp till en installerbar APK.

Här finns inga spelfiler någonstans, och inga laddas ner. Du behöver ett eget exemplar av spelet.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Byggaren

Byggaren är ett enda Windows-program. Den laddar ner verktygen den behöver (Android SDK, JDK, Git),
översätter din `SPEED2.EXE`, kompilerar porten och signerar APK:n med en egen nyckel.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Ladda ner `NFSU2-Android-Builder.exe` från [Releases](https://github.com/gangg111/nfsu2-android/releases) (taggar `builder-vX.Y.Z`).
2. **Spelmapp**: mappen med NFS Underground 2 och `SPEED2.EXE` version 1.2. Andra versioner nekas.
3. **Arbetsmapp**: här hamnar verktygen och bygget. Första bygget kräver cirka 8 GB ledigt, senare byggen cirka 3 GB.
4. **Speldata i APK**:
   * **Nej** (standard): en liten APK med bara porten. Spelfilerna kopierar du själv till `nfsu2` i telefonens
     internminne. Det är också rätt val för uppdateringar: en APK utan data installeras ovanpå vilket tidigare
     bygge som helst och behåller filerna som redan finns på telefonen.
   * **Ja**: spelfilerna läggs in i APK:n och kopieras till telefonen vid första starten.
     APK:n blir då lika stor som spelet.
5. **Signeringsnyckel**: skapas vid första bygget och sparas i `Documents\NFSU2 Android`. Spara en kopia (raden
   erbjuder en säkerhetskopia). Android installerar bara en uppdatering som är signerad med samma nyckel, så tappar du nyckeln
   måste du avinstallera spelet före nästa installation.
6. **Ikon**: portens ikon eller en egen PNG.
7. **Diagnostik**: ett bygge som skriver en detaljerad logg till `Download/NFSU2` på telefonen, för felrapporter.

Tryck på **Bygg**. APK:n sparas i `Documents\NFSU2 Android`. Vid start kollar byggaren om det finns en nyare version
av den själv.

### På telefonen

* Android 10 eller senare, 64-bitars (arm64-v8a), Vulkan 1.1 eller senare.
* Vid första starten ber spelet om åtkomst till alla filer: det läser spelet från `nfsu2` i internminnet
  och sparar spelsparningarna där, så att de finns kvar om du installerar om appen.

### Pekkontroller

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Gas- och bromspedal: dra förbi gaspedalens överkant för nitro, med en låga på pedalen medan den brinner.
* En växelspak som dyker upp med manuell växellåda och i dragrace: övre halvan växlar upp, nedre halvan ner.
* Tryck på spelets egen HUD: minikartan öppnar världskartan, ikonen för att gå in tar dig in på platsen, kuvertet öppnar meddelanden.
* I menyerna fungerar vänsterpilen hos bilhandlarna och i andra listor med pekning.
* En layoutredigerare: flytta varje kontroll, ställ in storleken på pixeln, dölj det du inte använder och spara
  namngivna layouter. Stilarna Klassisk, Xbox och PlayStation.

### Bygga för hand

Byggaren kör samma steg som skripten i det här förrådet: `scripts/` förbereder och översätter
`SPEED2.EXE`, `android/` är ett Gradle-projekt (`gradlew assembleRelease`). Se
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) för detaljerna om porten, och `builder/` för byggarens egen
källkod (`cmake -S builder -B builder/build -A x64`, sedan `cmake --build builder/build --config Release`).

### Tack till

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): omkompileringen, Android-körmiljön och startprogrammet.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): den statiska omkompilatorn, använd med patcharna i `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 på Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): egna GPU-drivrutiner på Adreno.
* Typsnittet Barlow Condensed (SIL Open Font License).

### Juridiskt

Need for Speed, Underground och alla tillhörande namn och material tillhör Electronic Arts Inc. Det här är ett
inofficiellt, icke-kommersiellt projekt för dig som äger spelet. Det innehåller inga programfiler, ingen musik, inga videor
eller modeller från spelet; byggaren fungerar bara med ett exemplar som du själv tillhandahåller. Koden som skrivits för det här
projektet släpps under MIT-licensen, tredjepartskomponenterna behåller sina egna licenser.
