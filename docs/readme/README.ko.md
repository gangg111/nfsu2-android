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
<b>한국어</b> ·
<a href="README.zh.md">中文</a> ·
<a href="README.th.md">ไทย</a>
</p>

### 안드로이드용 Need for Speed Underground 2

Need for Speed Underground 2의 네이티브 안드로이드 포트입니다. 직접 가지고 있는 PC판 게임으로 만듭니다.
`SPEED2.EXE`(버전 1.2)를 C로 정적 리컴파일하기 때문에 게임은 네이티브 ARM64 코드로 실행되고,
Direct3D 9는 DXVK를 통해 Vulkan으로 변환됩니다. 에뮬레이터도 JIT도 쓰지 않습니다.

이 저장소는 [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled)의 포크입니다.
리컴파일과 안드로이드 런타임은 원본 저장소에서 만들었습니다. 이 포크는 여기에 새로 다듬은 터치 오버레이와,
게임 폴더를 설치 가능한 APK로 만들어 주는 Windows용 빌더를 더했습니다.

여기에는 게임 파일이 전혀 들어 있지 않고, 따로 내려받지도 않습니다. 게임은 직접 가지고 있어야 합니다.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### 빌더

빌더는 Windows 프로그램 하나로 되어 있습니다. 필요한 도구(Android SDK, JDK, Git)를 내려받고,
`SPEED2.EXE`를 변환하고, 포트를 컴파일한 뒤 직접 만든 키로 APK에 서명합니다.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. [Releases](https://github.com/gangg111/nfsu2-android/releases)(태그 `builder-vX.Y.Z`)에서 `NFSU2-Android-Builder.exe`를 내려받습니다.
2. **게임 폴더**: `SPEED2.EXE` 버전 1.2가 있는 NFS Underground 2 폴더. 다른 버전은 받지 않습니다.
3. **작업 폴더**: 도구와 빌드 결과물이 들어갈 곳. 첫 빌드에는 약 8 GB, 그다음부터는 약 3 GB의 여유 공간이 필요합니다.
4. **APK에 게임 데이터**:
   * **아니요**(기본값): 포트만 들어 있는 작은 APK. 게임 파일은 휴대폰 내부 저장소의 `nfsu2`에
     직접 복사해야 합니다. 업데이트할 때도 이쪽을 고르면 됩니다. 데이터가 없는 APK는 이전의 어떤 빌드 위에도
     덮어 설치할 수 있고, 휴대폰에 이미 있는 파일은 그대로 남습니다.
   * **예**: 게임 파일이 APK 안에 들어가고, 처음 실행할 때 휴대폰으로 복사됩니다.
     그 대신 APK가 게임만큼 커집니다.
5. **서명 키**: 첫 빌드 때 만들어지고 `Documents\NFSU2 Android`에 보관됩니다. 사본을 꼭 남겨 두세요
   (이 항목에서 백업할 수 있습니다). 안드로이드는 같은 키로 서명된 업데이트만 설치하므로, 키를 잃어버리면
   다음 설치 전에 게임을 제거해야 합니다.
6. **아이콘**: 포트의 아이콘 또는 직접 준비한 PNG.
7. **진단**: 휴대폰의 `Download/NFSU2`에 자세한 로그를 남기는 빌드로, 버그 제보용입니다.

**빌드**를 누릅니다. APK는 `Documents\NFSU2 Android`에 저장됩니다. 빌더는 실행할 때 자신의 새 버전이
나왔는지 확인합니다.

### 휴대폰 쪽

* 안드로이드 10 이상, 64비트(arm64-v8a), Vulkan 1.1 이상.
* 처음 실행하면 게임이 모든 파일에 대한 접근 권한을 요청합니다. 게임은 내부 저장소의 `nfsu2`에서 읽어 오고
  세이브도 그곳에 저장하므로, 앱을 다시 설치해도 세이브가 남습니다.

### 터치 조작

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* 가속 페달과 브레이크 페달: 가속 페달 위쪽 끝을 넘어 밀어 올리면 니트로가 나가고, 분사되는 동안 페달에 불꽃이 표시됩니다.
* 수동 변속기를 쓸 때와 드래그 레이스에서 나타나는 기어 레버: 위쪽 절반은 시프트 업, 아래쪽 절반은 시프트 다운.
* 게임 자체 HUD를 탭해서 조작: 미니맵은 월드 맵을 열고, 진입 아이콘은 그 장소로 들어가고, 봉투는 메시지를 엽니다.
* 메뉴에서는 차량 선택 화면을 비롯한 목록의 왼쪽 화살표도 터치로 쓸 수 있습니다.
* 레이아웃 편집기: 모든 버튼을 옮기고, 크기를 픽셀 단위로 맞추고, 쓰지 않는 것은 숨기고,
  이름을 붙여 레이아웃을 저장할 수 있습니다. 클래식, Xbox, PlayStation 스타일을 제공합니다.

### 직접 빌드하기

빌더는 이 저장소의 스크립트와 같은 단계를 실행합니다. `scripts/`가 `SPEED2.EXE`를 준비하고 변환하며,
`android/`는 Gradle 프로젝트입니다(`gradlew assembleRelease`). 포트에 대한 자세한 내용은
[docs/ANDROID_PORT.md](../ANDROID_PORT.md)를, 빌더 자체의 소스는 `builder/`를 참고하세요
(`cmake -S builder -B builder/build -A x64` 다음에 `cmake --build builder/build --config Release`).

### 크레딧

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): 리컴파일, 안드로이드 런타임과 런처.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): 정적 리컴파일러. `patches/pcrecomp`의 패치를 적용해 사용합니다.
* [DXVK](https://github.com/doitsujin/dxvk): Vulkan 위의 Direct3D 9.
* [libadrenotools](https://github.com/bylaws/libadrenotools): Adreno용 커스텀 GPU 드라이버.
* Barlow Condensed 글꼴(SIL Open Font License).

### 법적 고지

Need for Speed, Underground 및 관련된 모든 명칭과 자료는 Electronic Arts Inc.의 소유입니다. 이 프로젝트는
게임 소유자를 위한 비공식, 비상업적 프로젝트입니다. 게임 바이너리, 음악, 동영상, 모델은 전혀 포함되어 있지 않으며,
빌더는 사용자가 제공한 사본으로만 작동합니다. 이 프로젝트를 위해 작성된 코드는 MIT License로 배포되며,
서드파티 구성 요소는 각자의 라이선스를 따릅니다.
