<p align="center">
<b>English</b> ·
<a href="docs/readme/README.pl.md">Polski</a> ·
<a href="docs/readme/README.es.md">Español</a> ·
<a href="docs/readme/README.fr.md">Français</a> ·
<a href="docs/readme/README.de.md">Deutsch</a> ·
<a href="docs/readme/README.it.md">Italiano</a> ·
<a href="docs/readme/README.nl.md">Nederlands</a> ·
<a href="docs/readme/README.sv.md">Svenska</a> ·
<a href="docs/readme/README.da.md">Dansk</a> ·
<a href="docs/readme/README.ja.md">日本語</a> ·
<a href="docs/readme/README.ko.md">한국어</a> ·
<a href="docs/readme/README.zh.md">中文</a> ·
<a href="docs/readme/README.th.md">ไทย</a>
</p>

### Need for Speed Underground 2 for Android

A native Android port of Need for Speed Underground 2, built from your own copy of the PC game.
`SPEED2.EXE` (version 1.2) is statically recompiled into C, so the game runs as native ARM64 code
with Direct3D 9 translated to Vulkan through DXVK. No emulator, no JIT.

This repository is a fork of [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
which did the recompilation and the Android runtime. On top of it this fork adds a reworked touch overlay
and a Windows builder that turns your game folder into an installable APK.

No game files are included anywhere here, and none are downloaded. You need your own copy of the game.

<p align="center">
<img src="docs/images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="docs/images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

The builder is a single Windows program. It downloads the tools it needs (Android SDK, JDK, Git),
translates your `SPEED2.EXE`, compiles the port and signs the APK with a key of your own.

<p align="center">
<img src="docs/images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Download `NFSU2-Android-Builder.exe` from [Releases](../../releases) (tags `builder-vX.Y.Z`).
2. **Game folder**: the NFS Underground 2 folder with `SPEED2.EXE` version 1.2. Other versions are refused.
3. **Work folder**: where the tools and the build go. The first build needs about 8 GB free, later ones about 3 GB.
4. **Game data in APK**:
   * **No** (default): a small APK with the port only. Copy the game files to `nfsu2` in the phone's
     internal storage yourself. This is also the right choice for updates: an APK without data installs
     over any earlier build and keeps the files already on the phone.
   * **Yes**: the game files go inside the APK and are copied to the phone on the first start.
     The APK is then as large as the game.
5. **Signing key**: made on the first build and kept in `Documents\NFSU2 Android`. Keep a copy (the row
   offers a backup). Android only installs an update signed with the same key, so a lost key means
   uninstalling the game before the next install.
6. **Icon**: the port's icon, or a PNG of your own.
7. **Diagnostics**: a build that writes a detailed log to `Download/NFSU2` on the phone, for bug reports.

Press **Build**. The APK is saved to `Documents\NFSU2 Android`. The builder checks for a newer version of
itself on start.

### On the phone

* Android 10 or newer, 64-bit (arm64-v8a), Vulkan 1.1 or newer.
* On the first start the game asks for access to all files: it reads the game from `nfsu2` in internal
  storage and keeps saves there, so they survive reinstalling the app.

### Touch controls

<p align="center">
<img src="docs/images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="docs/images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Gas and brake pedals: slide past the top of the gas pedal for nitrous, with a flame on the pedal while it burns.
* A gear shifter that appears with the manual transmission and in drag races: the upper half shifts up, the lower half down.
* Taps on the game's own HUD: the minimap opens the world map, the engage icon enters the place, the envelope opens messages.
* In menus the left arrow of the car lots and other lists works by touch.
* A layout editor: move every control, set its size to the exact pixel, hide what you do not use and save
  named layouts. Classic, Xbox and PlayStation styles.

### Building by hand

The builder runs the same steps as the scripts in this repository: `scripts/` prepares and translates
`SPEED2.EXE`, `android/` is a Gradle project (`gradlew assembleRelease`). See
[docs/ANDROID_PORT.md](docs/ANDROID_PORT.md) for the details of the port, and `builder/` for the builder's own
source (`cmake -S builder -B builder/build -A x64`, then `cmake --build builder/build --config Release`).

### Credits

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): the recompilation, the Android runtime and launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): the static recompiler, used with the patches in `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 on Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): custom GPU drivers on Adreno.
* Barlow Condensed font (SIL Open Font License).

### Legal

Need for Speed, Underground and all related names and materials belong to Electronic Arts Inc. This is an
unofficial, non-commercial project for owners of the game. It contains no game binaries, music, videos or
models; the builder only works with a copy you provide. The code written for this project is released under
the MIT License, the third-party components keep their own licenses.
