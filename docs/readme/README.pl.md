<p align="center">
<a href="../../README.md">English</a> ·
<b>Polski</b> ·
<a href="README.es.md">Español</a> ·
<a href="README.fr.md">Français</a> ·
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

### Need for Speed Underground 2 na Androida

Natywny port Need for Speed Underground 2 na Androida, budowany z Twojej własnej kopii gry na PC.
`SPEED2.EXE` (wersja 1.2) jest statycznie rekompilowany do C, więc gra działa jako natywny kod ARM64,
a Direct3D 9 jest tłumaczony na Vulkan przez DXVK. Bez emulatora, bez JIT.

To repozytorium jest forkiem [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
w którym powstały rekompilacja i środowisko uruchomieniowe na Androida. Ten fork dokłada do tego przerobioną
nakładkę dotykową oraz program dla Windows, który zamienia Twój folder z grą w instalowalny APK.

Nigdzie tutaj nie ma plików gry i żadne nie są pobierane. Potrzebujesz własnej kopii gry.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

Builder to jeden program dla Windows. Pobiera potrzebne narzędzia (Android SDK, JDK, Git),
tłumaczy Twój `SPEED2.EXE`, kompiluje port i podpisuje APK Twoim własnym kluczem.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Pobierz `NFSU2-Android-Builder.exe` z [Releases](https://github.com/gangg111/nfsu2-android/releases) (tagi `builder-vX.Y.Z`).
2. **Folder gry**: folder NFS Underground 2 z `SPEED2.EXE` w wersji 1.2. Inne wersje są odrzucane.
3. **Folder roboczy**: tu trafiają narzędzia i pliki budowania. Pierwsze budowanie potrzebuje około 8 GB wolnego miejsca, kolejne około 3 GB.
4. **Dane gry w APK**:
   * **Nie** (domyślnie): mały APK z samym portem. Pliki gry skopiuj sam do `nfsu2` w pamięci wewnętrznej
     telefonu. To też właściwy wybór przy aktualizacjach: APK bez danych instaluje się na każdą wcześniejszą
     wersję i zostawia pliki, które już są w telefonie.
   * **Tak**: pliki gry trafiają do APK i są kopiowane do telefonu przy pierwszym uruchomieniu.
     APK jest wtedy tak duży jak gra.
5. **Klucz podpisu**: tworzony przy pierwszym budowaniu i trzymany w `Documents\NFSU2 Android`. Zrób jego kopię (wiersz
   ma do tego przycisk). Android instaluje aktualizację tylko wtedy, gdy jest podpisana tym samym kluczem, więc
   utrata klucza oznacza odinstalowanie gry przed następną instalacją.
6. **Ikona**: ikona portu albo Twój własny plik PNG.
7. **Diagnostyka**: wersja, która zapisuje szczegółowy log w `Download/NFSU2` na telefonie, do zgłaszania błędów.

Naciśnij **Buduj**. APK zostaje zapisany w `Documents\NFSU2 Android`. Przy starcie builder sprawdza, czy jest
jego nowsza wersja.

### Na telefonie

* Android 10 lub nowszy, 64-bitowy (arm64-v8a), Vulkan 1.1 lub nowszy.
* Przy pierwszym uruchomieniu gra prosi o dostęp do wszystkich plików: czyta grę z `nfsu2` w pamięci
  wewnętrznej i tam trzyma zapisy, więc przetrwają ponowną instalację aplikacji.

### Sterowanie dotykowe

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Pedały gazu i hamulca: przesuń palec ponad górną krawędź gazu, żeby odpalić nitro; dopóki się pali, na pedale widać płomień.
* Lewarek zmiany biegów, który pojawia się przy ręcznej skrzyni i w wyścigach drag: górna połowa zmienia bieg w górę, dolna w dół.
* Stuknięcia w HUD samej gry: minimapa otwiera mapę świata, ikona wejścia wprowadza do miejsca, koperta otwiera wiadomości.
* W menu lewa strzałka salonów samochodowych i innych list działa na dotyk.
* Edytor układu: przesuń każdą kontrolkę, ustaw jej rozmiar co do piksela, ukryj to, czego nie używasz, i zapisuj
  nazwane układy. Style Classic, Xbox i PlayStation.

### Budowanie ręczne

Builder wykonuje te same kroki co skrypty w tym repozytorium: `scripts/` przygotowuje i tłumaczy
`SPEED2.EXE`, `android/` to projekt Gradle (`gradlew assembleRelease`). Szczegóły portu opisuje
[docs/ANDROID_PORT.md](../ANDROID_PORT.md), a źródła samego buildera są w `builder/`
(`cmake -S builder -B builder/build -A x64`, potem `cmake --build builder/build --config Release`).

### Podziękowania

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): rekompilacja, środowisko uruchomieniowe na Androida i launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): statyczny rekompilator, używany z łatkami z `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 na Vulkanie.
* [libadrenotools](https://github.com/bylaws/libadrenotools): własne sterowniki GPU na Adreno.
* Czcionka Barlow Condensed (SIL Open Font License).

### Informacje prawne

Need for Speed, Underground oraz wszystkie powiązane nazwy i materiały należą do Electronic Arts Inc. To
nieoficjalny, niekomercyjny projekt dla posiadaczy gry. Nie zawiera plików wykonywalnych gry, muzyki, filmów
ani modeli; builder działa wyłącznie z kopią, którą sam dostarczysz. Kod napisany na potrzeby tego projektu jest
udostępniony na licencji MIT, komponenty zewnętrzne zachowują własne licencje.
