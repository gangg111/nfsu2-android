<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<b>Français</b> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.it.md">Italiano</a> ·
<a href="README.nl.md">Nederlands</a> ·
<a href="README.sv.md">Svenska</a> ·
<a href="README.da.md">Dansk</a> ·
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 pour Android

Un portage Android natif de Need for Speed Underground 2, construit à partir de votre propre copie du jeu PC.
`SPEED2.EXE` (version 1.2) est recompilé statiquement en C : le jeu tourne donc en code ARM64 natif,
avec Direct3D 9 traduit en Vulkan par DXVK. Pas d'émulateur, pas de JIT.

Ce dépôt est un fork de [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
qui a réalisé la recompilation et l'environnement d'exécution Android. Ce fork y ajoute des commandes tactiles
retravaillées et un programme Windows qui transforme votre dossier de jeu en APK installable.

Aucun fichier du jeu n'est inclus ici, et aucun n'est téléchargé. Il vous faut votre propre copie du jeu.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

Le builder est un programme Windows unique. Il télécharge les outils nécessaires (Android SDK, JDK, Git),
traduit votre `SPEED2.EXE`, compile le portage et signe l'APK avec votre propre clé.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Téléchargez `NFSU2-Android-Builder.exe` depuis [Releases](https://github.com/gangg111/nfsu2-android/releases) (tags `builder-vX.Y.Z`).
2. **Dossier du jeu** : le dossier de NFS Underground 2 contenant `SPEED2.EXE` en version 1.2. Les autres versions sont refusées.
3. **Dossier de travail** : l'emplacement des outils et de la compilation. La première compilation demande environ 8 Go libres, les suivantes environ 3 Go.
4. **Données du jeu dans l'APK** :
   * **Non** (par défaut) : un petit APK qui ne contient que le portage. Copiez vous-même les fichiers du jeu dans `nfsu2`
     sur la mémoire interne du téléphone. C'est aussi le bon choix pour les mises à jour : un APK sans données s'installe
     par-dessus n'importe quelle version précédente et garde les fichiers déjà présents sur le téléphone.
   * **Oui** : les fichiers du jeu sont placés dans l'APK et copiés sur le téléphone au premier lancement.
     L'APK pèse alors autant que le jeu.
5. **Clé de signature** : créée à la première compilation et conservée dans `Documents\NFSU2 Android`. Gardez-en une copie
   (la ligne propose une sauvegarde). Android n'installe une mise à jour que si elle est signée avec la même clé : perdre
   la clé oblige donc à désinstaller le jeu avant l'installation suivante.
6. **Icône** : l'icône du portage, ou un PNG de votre choix.
7. **Diagnostic** : une version qui écrit un journal détaillé dans `Download/NFSU2` sur le téléphone, pour signaler des bugs.

Appuyez sur **Compiler**. L'APK est enregistré dans `Documents\NFSU2 Android`. Au démarrage, le builder vérifie s'il
existe une version plus récente de lui-même.

### Sur le téléphone

* Android 10 ou plus récent, 64 bits (arm64-v8a), Vulkan 1.1 ou plus récent.
* Au premier lancement, le jeu demande l'accès à tous les fichiers : il lit le jeu depuis `nfsu2` sur la mémoire
  interne et y garde les sauvegardes, qui survivent ainsi à une réinstallation de l'application.

### Commandes tactiles

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Pédales d'accélérateur et de frein : glissez au-delà du haut de l'accélérateur pour le nitro, avec une flamme sur la pédale tant qu'il brûle.
* Un levier de vitesses qui apparaît avec la boîte manuelle et dans les courses de drag : la moitié haute monte un rapport, la moitié basse le descend.
* Des appuis sur le HUD du jeu lui-même : la minicarte ouvre la carte du monde, l'icône d'entrée fait entrer dans le lieu, l'enveloppe ouvre les messages.
* Dans les menus, la flèche gauche des concessionnaires et des autres listes fonctionne au toucher.
* Un éditeur de disposition : déplacez chaque commande, réglez sa taille au pixel près, masquez ce dont vous ne vous servez pas
  et enregistrez des dispositions nommées. Styles Classic, Xbox et PlayStation.

### Compiler à la main

Le builder exécute les mêmes étapes que les scripts de ce dépôt : `scripts/` prépare et traduit
`SPEED2.EXE`, `android/` est un projet Gradle (`gradlew assembleRelease`). Voir
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) pour les détails du portage, et `builder/` pour le code source du builder
lui-même (`cmake -S builder -B builder/build -A x64`, puis `cmake --build builder/build --config Release`).

### Remerciements

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled) : la recompilation, l'environnement d'exécution Android et le lanceur.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp) : le recompilateur statique, utilisé avec les correctifs de `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk) : Direct3D 9 sur Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools) : pilotes GPU personnalisés sur Adreno.
* Police Barlow Condensed (SIL Open Font License).

### Mentions légales

Need for Speed, Underground ainsi que tous les noms et contenus associés appartiennent à Electronic Arts Inc. Il s'agit
d'un projet non officiel et non commercial destiné aux possesseurs du jeu. Il ne contient ni exécutables, ni musique,
ni vidéos, ni modèles du jeu ; le builder fonctionne uniquement avec une copie que vous fournissez. Le code écrit pour
ce projet est publié sous licence MIT, les composants tiers conservent leurs propres licences.
