<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.de.md">Deutsch</a> ·
<b>Italiano</b> ·
<a href="README.nl.md">Nederlands</a> ·
<a href="README.sv.md">Svenska</a> ·
<a href="README.da.md">Dansk</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 per Android

Un port nativo per Android di Need for Speed Underground 2, creato a partire dalla tua copia del gioco per PC.
`SPEED2.EXE` (versione 1.2) viene ricompilato staticamente in C, quindi il gioco gira come codice ARM64 nativo
e Direct3D 9 viene tradotto in Vulkan tramite DXVK. Niente emulatore, niente JIT.

Questo repository è un fork di [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
che ha realizzato la ricompilazione e il runtime Android. Questo fork aggiunge un overlay touch rifatto
e un builder per Windows che trasforma la cartella del gioco in un APK installabile.

Qui non c'è alcun file del gioco e nessuno viene scaricato. Ti serve una tua copia del gioco.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

Il builder è un unico programma per Windows. Scarica gli strumenti necessari (Android SDK, JDK, Git),
traduce il tuo `SPEED2.EXE`, compila il port e firma l'APK con una chiave tutta tua.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Scarica `NFSU2-Android-Builder.exe` dalla pagina [Releases](https://github.com/gangg111/nfsu2-android/releases) (tag `builder-vX.Y.Z`).
2. **Cartella del gioco**: la cartella di NFS Underground 2 con `SPEED2.EXE` versione 1.2. Le altre versioni vengono rifiutate.
3. **Cartella di lavoro**: qui finiscono gli strumenti e la compilazione. La prima compilazione richiede circa 8 GB liberi, le successive circa 3 GB.
4. **Dati del gioco nell'APK**:
   * **No** (predefinito): un APK piccolo che contiene solo il port. I file del gioco li copi tu in `nfsu2` nella
     memoria interna del telefono. È anche la scelta giusta per gli aggiornamenti: un APK senza dati si installa
     sopra qualsiasi compilazione precedente e lascia al loro posto i file già presenti sul telefono.
   * **Sì**: i file del gioco vengono inseriti nell'APK e copiati sul telefono al primo avvio.
     L'APK diventa grande quanto il gioco.
5. **Chiave di firma**: viene creata alla prima compilazione e conservata in `Documents\NFSU2 Android`. Tienine una copia (la riga
   offre un backup). Android installa un aggiornamento solo se è firmato con la stessa chiave, quindi se perdi la chiave
   devi disinstallare il gioco prima dell'installazione successiva.
6. **Icona**: l'icona del port oppure un tuo PNG.
7. **Diagnostica**: una compilazione che scrive un log dettagliato in `Download/NFSU2` sul telefono, utile per segnalare i bug.

Premi **Compila**. L'APK viene salvato in `Documents\NFSU2 Android`. All'avvio il builder controlla se esiste
una sua versione più recente.

### Sul telefono

* Android 10 o successivo, 64 bit (arm64-v8a), Vulkan 1.1 o successivo.
* Al primo avvio il gioco chiede l'accesso a tutti i file: legge il gioco da `nfsu2` nella memoria
  interna e ci salva anche i salvataggi, così sopravvivono alla reinstallazione dell'app.

### Controlli touch

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Pedali di gas e freno: scorri oltre la parte alta del pedale del gas per il nitro, con una fiamma sul pedale finché brucia.
* Una leva del cambio che compare con il cambio manuale e nelle gare di accelerazione: la metà superiore scala in su, quella inferiore in giù.
* Tocchi sull'HUD del gioco: la minimappa apre la mappa del mondo, l'icona di ingresso ti fa entrare nel luogo, la busta apre i messaggi.
* Nei menu la freccia sinistra dei concessionari e delle altre liste funziona con il tocco.
* Un editor del layout: sposta ogni comando, imposta la sua dimensione al pixel, nascondi ciò che non usi e salva
  layout con un nome. Stili Classico, Xbox e PlayStation.

### Compilare a mano

Il builder esegue gli stessi passaggi degli script di questo repository: `scripts/` prepara e traduce
`SPEED2.EXE`, `android/` è un progetto Gradle (`gradlew assembleRelease`). Vedi
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) per i dettagli del port e `builder/` per il codice sorgente del builder
(`cmake -S builder -B builder/build -A x64`, poi `cmake --build builder/build --config Release`).

### Riconoscimenti

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): la ricompilazione, il runtime Android e il launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): il ricompilatore statico, usato con le patch in `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 su Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): driver GPU personalizzati su Adreno.
* Font Barlow Condensed (SIL Open Font License).

### Note legali

Need for Speed, Underground e tutti i nomi e materiali correlati appartengono a Electronic Arts Inc. Questo è un
progetto non ufficiale e senza scopo di lucro per chi possiede il gioco. Non contiene eseguibili, musica, video o
modelli del gioco; il builder funziona solo con una copia fornita da te. Il codice scritto per questo progetto è
rilasciato sotto licenza MIT, i componenti di terze parti mantengono le proprie licenze.
