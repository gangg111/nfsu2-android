<p align="center">
<a href="../../README.md">English</a> ·
<a href="README.pl.md">Polski</a> ·
<b>Español</b> ·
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

### Need for Speed Underground 2 para Android

Un port nativo de Need for Speed Underground 2 para Android, creado a partir de tu propia copia del juego de PC.
`SPEED2.EXE` (versión 1.2) se recompila estáticamente a C, así que el juego se ejecuta como código ARM64 nativo,
con Direct3D 9 traducido a Vulkan mediante DXVK. Sin emulador y sin JIT.

Este repositorio es un fork de [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled),
que hizo la recompilación y el entorno de ejecución para Android. Sobre esa base, este fork añade un control
táctil rehecho y un programa para Windows que convierte la carpeta de tu juego en un APK instalable.

Aquí no se incluye ningún archivo del juego y tampoco se descarga ninguno. Necesitas tu propia copia del juego.

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### Builder

El builder es un único programa para Windows. Descarga las herramientas que necesita (Android SDK, JDK, Git),
traduce tu `SPEED2.EXE`, compila el port y firma el APK con una clave propia.

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. Descarga `NFSU2-Android-Builder.exe` desde [Releases](https://github.com/gangg111/nfsu2-android/releases) (etiquetas `builder-vX.Y.Z`).
2. **Carpeta del juego**: la carpeta de NFS Underground 2 con `SPEED2.EXE` versión 1.2. Otras versiones se rechazan.
3. **Carpeta de trabajo**: donde van las herramientas y la compilación. La primera compilación necesita unos 8 GB libres; las siguientes, unos 3 GB.
4. **Datos del juego en el APK**:
   * **No** (predeterminado): un APK pequeño solo con el port. Copia tú mismo los archivos del juego a `nfsu2`
     en el almacenamiento interno del teléfono. También es la opción adecuada para actualizar: un APK sin datos
     se instala encima de cualquier versión anterior y conserva los archivos que ya están en el teléfono.
   * **Sí**: los archivos del juego van dentro del APK y se copian al teléfono en el primer inicio.
     El APK ocupa entonces lo mismo que el juego.
5. **Clave de firma**: se crea en la primera compilación y se guarda en `Documents\NFSU2 Android`. Guarda una copia
   (la fila ofrece hacerla). Android solo instala una actualización firmada con la misma clave, así que si pierdes
   la clave tendrás que desinstalar el juego antes de la siguiente instalación.
6. **Icono**: el icono del port o un PNG propio.
7. **Diagnóstico**: una compilación que escribe un registro detallado en `Download/NFSU2` del teléfono, para informar de errores.

Pulsa **Compilar**. El APK se guarda en `Documents\NFSU2 Android`. Al iniciarse, el builder comprueba si hay una
versión más nueva de sí mismo.

### En el teléfono

* Android 10 o posterior, de 64 bits (arm64-v8a), Vulkan 1.1 o posterior.
* En el primer inicio el juego pide acceso a todos los archivos: lee el juego desde `nfsu2` en el almacenamiento
  interno y guarda allí las partidas, así que se conservan aunque reinstales la aplicación.

### Controles táctiles

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* Pedales de acelerador y freno: desliza más allá del borde superior del acelerador para usar el nitro; mientras se consume, el pedal muestra una llama.
* Una palanca de cambios que aparece con la caja manual y en las carreras de drag: la mitad superior sube de marcha, la inferior baja.
* Toques en el propio HUD del juego: el minimapa abre el mapa del mundo, el icono de entrar te lleva al lugar y el sobre abre los mensajes.
* En los menús, la flecha izquierda de los concesionarios y de otras listas funciona al tocarla.
* Un editor de diseño: mueve cada control, ajusta su tamaño al píxel exacto, oculta lo que no uses y guarda
  diseños con nombre. Estilos Classic, Xbox y PlayStation.

### Compilar a mano

El builder ejecuta los mismos pasos que los scripts de este repositorio: `scripts/` prepara y traduce
`SPEED2.EXE`, y `android/` es un proyecto de Gradle (`gradlew assembleRelease`). Consulta
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) para los detalles del port, y `builder/` para el código fuente del propio
builder (`cmake -S builder -B builder/build -A x64`, y después `cmake --build builder/build --config Release`).

### Créditos

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): la recompilación, el entorno de ejecución para Android y el launcher.
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): el recompilador estático, usado con los parches de `patches/pcrecomp`.
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 sobre Vulkan.
* [libadrenotools](https://github.com/bylaws/libadrenotools): controladores de GPU personalizados en Adreno.
* Fuente Barlow Condensed (SIL Open Font License).

### Aviso legal

Need for Speed, Underground y todos los nombres y materiales relacionados pertenecen a Electronic Arts Inc. Este es
un proyecto no oficial y sin ánimo de lucro para quienes tienen el juego. No contiene binarios, música, vídeos ni
modelos del juego; el builder solo funciona con una copia que aportes tú. El código escrito para este proyecto se
publica bajo la licencia MIT, y los componentes de terceros mantienen sus propias licencias.
