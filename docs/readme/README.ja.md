<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
<a href="README.de.md">Deutsch</a> ·
<a href="README.it.md">Italiano</a> ·
<a href="README.nl.md">Nederlands</a> ·
<a href="README.sv.md">Svenska</a> ·
<a href="README.da.md">Dansk</a> ·
<b>日本語</b> ·
<a href="README.ko.md">한국어</a> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### Android 版 Need for Speed Underground 2

Need for Speed Underground 2 のネイティブ Android 移植版です。お手持ちの PC 版ゲームから作ります。
`SPEED2.EXE`（バージョン 1.2）を C に静的リコンパイルしているので、ゲームはネイティブの ARM64 コードとして動き、
Direct3D 9 は DXVK で Vulkan に変換されます。エミュレーターも JIT も使いません。

このリポジトリは [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled) のフォークです。
リコンパイルと Android ランタイムはそちらで作られました。このフォークではタッチオーバーレイを作り直し、
ゲームフォルダーからインストールできる APK を作る Windows 用ビルダーを追加しています。

ここにはゲームファイルは一切含まれておらず、ダウンロードもされません。ゲーム本体はご自分で用意してください。

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### ビルダー

ビルダーは Windows 用のプログラム 1 本だけです。必要なツール（Android SDK、JDK、Git）をダウンロードし、
`SPEED2.EXE` を変換して移植版をコンパイルし、あなた自身のキーで APK に署名します。

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. [Releases](https://github.com/gangg111/nfsu2-android/releases)（タグ `builder-vX.Y.Z`）から `NFSU2-Android-Builder.exe` をダウンロードします。
2. **ゲームフォルダー**: `SPEED2.EXE` バージョン 1.2 が入った NFS Underground 2 のフォルダー。ほかのバージョンは受け付けません。
3. **作業フォルダー**: ツールとビルド結果を置く場所。初回のビルドには約 8 GB、2 回目以降は約 3 GB の空きが必要です。
4. **APK にゲームデータ**:
   * **いいえ**（デフォルト）: 移植版だけの小さな APK。ゲームファイルはスマホの内部ストレージの `nfsu2` に
     ご自分でコピーしてください。アップデートのときもこちらを選びます。データなしの APK は以前のどのビルドにも
     上書きインストールでき、スマホにあるファイルはそのまま残ります。
   * **はい**: ゲームファイルを APK に入れ、初回起動時にスマホへコピーします。
     その分 APK はゲームと同じくらいの大きさになります。
5. **署名キー**: 初回のビルドで作られ、`Documents\NFSU2 Android` に保存されます。コピーを取っておいてください
   （この行からバックアップできます）。Android は同じキーで署名されたアップデートしかインストールしないため、
   キーをなくすと次のインストールの前にゲームをアンインストールすることになります。
6. **アイコン**: 移植版のアイコンか、ご自分の PNG。
7. **診断**: スマホの `Download/NFSU2` に詳しいログを書き出すビルド。不具合の報告用です。

**ビルド** を押します。APK は `Documents\NFSU2 Android` に保存されます。ビルダーは起動時に新しいバージョンが
出ていないか確認します。

### スマホ側

* Android 10 以降、64 ビット（arm64-v8a）、Vulkan 1.1 以降。
* 初回起動時にゲームが全ファイルへのアクセスを求めます。ゲームは内部ストレージの `nfsu2` から読み込まれ、
  セーブデータもそこに保存されるので、アプリを入れ直してもセーブは消えません。

### タッチ操作

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* アクセルとブレーキのペダル: アクセルペダルの上端より先へ指を滑らせるとニトロ。噴射中はペダルに炎が出ます。
* マニュアルトランスミッションのときとドラッグレースで出るシフトレバー: 上半分でシフトアップ、下半分でシフトダウン。
* ゲーム本来の HUD をタップして操作: ミニマップでワールドマップ、エンゲージアイコンでその場所に入り、封筒でメッセージを開きます。
* メニューでは、車の選択画面などのリストにある左矢印もタッチで使えます。
* レイアウトエディター: すべてのボタンを動かし、サイズを 1 ピクセル単位で決め、使わないものを隠し、
  名前を付けてレイアウトを保存できます。クラシック、Xbox、PlayStation のスタイルがあります。

### 手動でビルドする

ビルダーはこのリポジトリのスクリプトと同じ手順を実行します。`scripts/` が `SPEED2.EXE` を準備して変換し、
`android/` は Gradle プロジェクトです（`gradlew assembleRelease`）。移植の詳細は
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) を、ビルダー自体のソースは `builder/` を見てください
（`cmake -S builder -B builder/build -A x64` のあと `cmake --build builder/build --config Release`）。

### クレジット

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): リコンパイル、Android ランタイムとランチャー。
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): 静的リコンパイラー。`patches/pcrecomp` のパッチを当てて使用。
* [DXVK](https://github.com/doitsujin/dxvk): Vulkan 上の Direct3D 9。
* [libadrenotools](https://github.com/bylaws/libadrenotools): Adreno 用のカスタム GPU ドライバー。
* Barlow Condensed フォント（SIL Open Font License）。

### 法的事項

Need for Speed、Underground および関連するすべての名称と素材は Electronic Arts Inc. に帰属します。これは
ゲームの所有者向けの非公式かつ非営利のプロジェクトです。ゲームのバイナリ、音楽、動画、モデルは一切含まれておらず、
ビルダーはあなたが用意したコピーに対してのみ動作します。このプロジェクトのために書かれたコードは MIT License で
公開されており、サードパーティのコンポーネントはそれぞれのライセンスに従います。
