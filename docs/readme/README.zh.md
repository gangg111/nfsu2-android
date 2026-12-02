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
<a href="README.ja.md">日本語</a> ·
<a href="README.ko.md">한국어</a> ·
<b>中文</b> ·
<a href="README.th.md">ไทย</a>
</p>

### Android 版 Need for Speed Underground 2

Need for Speed Underground 2 的原生 Android 移植版，用你自己擁有的 PC 版遊戲建置而成。
`SPEED2.EXE`（1.2 版）經過靜態重新編譯轉成 C，因此遊戲以原生 ARM64 程式碼執行，
Direct3D 9 則透過 DXVK 轉譯為 Vulkan。不用模擬器，也不用 JIT。

這個儲存庫是 [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled) 的分支，
重新編譯和 Android 執行環境都是在那裡完成的。這個分支在此基礎上加入了重新設計的觸控介面，
以及一個能把你的遊戲資料夾做成可安裝 APK 的 Windows 建置工具。

這裡沒有附帶任何遊戲檔案，也不會下載任何遊戲檔案。你需要自己擁有這款遊戲。

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### 建置工具

建置工具是單一的 Windows 程式。它會下載所需的工具（Android SDK、JDK、Git），
轉譯你的 `SPEED2.EXE`，編譯移植版，再用你自己的金鑰簽署 APK。

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. 從 [Releases](https://github.com/gangg111/nfsu2-android/releases)（標籤 `builder-vX.Y.Z`）下載 `NFSU2-Android-Builder.exe`。
2. **遊戲資料夾**：含有 1.2 版 `SPEED2.EXE` 的 NFS Underground 2 資料夾。其他版本會被拒絕。
3. **工作資料夾**：存放工具和建置結果的位置。第一次建置約需 8 GB 可用空間，之後每次約 3 GB。
4. **APK 內含遊戲資料**：
   * **否**（預設）：只含移植版的小型 APK。遊戲檔案要由你自己複製到手機內部儲存空間的 `nfsu2`。
     更新時也應選這一項：不含資料的 APK 可以直接覆蓋安裝在任何舊版本上，手機裡已有的檔案會保留下來。
   * **是**：遊戲檔案會放進 APK，並在第一次啟動時複製到手機。
     這樣 APK 會和遊戲一樣大。
5. **簽署金鑰**：第一次建置時產生，保存在 `Documents\NFSU2 Android`。請留一份備份（這一列有備份功能）。
   Android 只會安裝以同一把金鑰簽署的更新，所以金鑰遺失的話，下次安裝前就得先解除安裝遊戲。
6. **圖示**：移植版的圖示，或是你自己的 PNG。
7. **診斷**：一種會在手機的 `Download/NFSU2` 寫入詳細記錄的建置，用於回報錯誤。

按下 **建置**。APK 會儲存在 `Documents\NFSU2 Android`。建置工具啟動時會檢查自己是否有新版本。

### 手機端

* Android 10 以上，64 位元（arm64-v8a），Vulkan 1.1 以上。
* 第一次啟動時，遊戲會要求存取所有檔案的權限：遊戲從內部儲存空間的 `nfsu2` 讀取，
  存檔也放在那裡，所以重新安裝 App 後存檔依然在。

### 觸控操作

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* 油門和煞車踏板：手指滑過油門踏板頂端就會噴氮氣，噴射期間踏板上會出現火焰。
* 換檔桿：使用手排變速箱以及在直線加速賽中會出現，上半部升檔，下半部降檔。
* 直接點選遊戲本身的 HUD：小地圖開啟世界地圖，進入圖示進入該地點，信封開啟訊息。
* 在選單中，選車畫面等清單的左箭頭也能用觸控操作。
* 版面配置編輯器：可以移動每個按鍵、以像素為單位精確設定大小、隱藏用不到的按鍵，
  並把版面配置命名儲存。提供經典、Xbox 和 PlayStation 三種樣式。

### 手動建置

建置工具執行的步驟和本儲存庫中的腳本相同：`scripts/` 負責準備並轉譯 `SPEED2.EXE`，
`android/` 是 Gradle 專案（`gradlew assembleRelease`）。移植的細節請見
[docs/ANDROID_PORT.md](../ANDROID_PORT.md)，建置工具本身的原始碼在 `builder/`
（先執行 `cmake -S builder -B builder/build -A x64`，再執行 `cmake --build builder/build --config Release`）。

### 致謝

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled)：重新編譯、Android 執行環境和啟動器。
* [pcrecomp](https://github.com/sp00nznet/pcrecomp)：靜態重新編譯器，搭配 `patches/pcrecomp` 中的修補程式使用。
* [DXVK](https://github.com/doitsujin/dxvk)：在 Vulkan 上執行 Direct3D 9。
* [libadrenotools](https://github.com/bylaws/libadrenotools)：Adreno 的自訂 GPU 驅動程式。
* Barlow Condensed 字型（SIL Open Font License）。

### 法律聲明

Need for Speed、Underground 以及所有相關名稱和素材均屬於 Electronic Arts Inc.。這是一個為遊戲擁有者製作的
非官方、非商業專案。專案中不含任何遊戲執行檔、音樂、影片或模型；建置工具只會處理你自己提供的遊戲複本。
為本專案撰寫的程式碼以 MIT License 釋出，第三方元件各自沿用其原有授權。
