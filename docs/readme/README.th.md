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
<a href="README.zh.md">中文</a> ·
<b>ไทย</b>
</p>

### Need for Speed Underground 2 สำหรับ Android

พอร์ต Android แบบเนทีฟของ Need for Speed Underground 2 สร้างจากเกมเวอร์ชัน PC ที่คุณมีอยู่เอง
`SPEED2.EXE` (เวอร์ชัน 1.2) ถูกคอมไพล์ใหม่แบบสแตติกเป็นภาษา C เกมจึงรันเป็นโค้ด ARM64 แบบเนทีฟ
ส่วน Direct3D 9 จะถูกแปลงเป็น Vulkan ผ่าน DXVK ไม่ใช้อีมูเลเตอร์ และไม่ใช้ JIT

รีโพนี้เป็นฟอร์กของ [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled)
ซึ่งเป็นผู้ทำการคอมไพล์ใหม่และรันไทม์บน Android ฟอร์กนี้เพิ่มปุ่มควบคุมแบบสัมผัสที่ปรับปรุงใหม่
และโปรแกรมสร้างบน Windows ที่เปลี่ยนโฟลเดอร์เกมของคุณให้เป็น APK ที่ติดตั้งได้

ที่นี่ไม่มีไฟล์เกมรวมอยู่เลย และไม่มีการดาวน์โหลดไฟล์เกมใดๆ คุณต้องมีเกมเป็นของตัวเอง

<p align="center">
<img src="../images/android_race_action.png" alt="Night race on Android" width="420"/>
<img src="../images/android_garage_tuning.png" alt="Garage" width="420"/>
</p>

### โปรแกรมสร้าง

โปรแกรมสร้างเป็นโปรแกรม Windows ตัวเดียว มันจะดาวน์โหลดเครื่องมือที่จำเป็น (Android SDK, JDK, Git)
แปลง `SPEED2.EXE` ของคุณ คอมไพล์พอร์ต แล้วลงนาม APK ด้วยคีย์ของคุณเอง

<p align="center">
<img src="../images/builder-ui.png" alt="NFSU2 Android Builder" width="560"/>
</p>

1. ดาวน์โหลด `NFSU2-Android-Builder.exe` จาก [Releases](https://github.com/gangg111/nfsu2-android/releases) (แท็ก `builder-vX.Y.Z`)
2. **โฟลเดอร์เกม**: โฟลเดอร์ NFS Underground 2 ที่มี `SPEED2.EXE` เวอร์ชัน 1.2 เวอร์ชันอื่นจะไม่รับ
3. **โฟลเดอร์ทำงาน**: ที่เก็บเครื่องมือและผลการสร้าง การสร้างครั้งแรกต้องใช้พื้นที่ว่างประมาณ 8 GB ครั้งต่อๆ ไปประมาณ 3 GB
4. **ข้อมูลเกมใน APK**:
   * **ไม่** (ค่าเริ่มต้น): APK ขนาดเล็กที่มีแค่ตัวพอร์ต คุณต้องคัดลอกไฟล์เกมไปไว้ที่ `nfsu2`
     ในที่เก็บข้อมูลภายในโทรศัพท์เอง ตัวเลือกนี้เหมาะสำหรับการอัปเดตด้วย เพราะ APK ที่ไม่มีข้อมูลเกม
     ติดตั้งทับเวอร์ชันก่อนหน้าได้ทุกเวอร์ชัน และไฟล์ที่อยู่ในโทรศัพท์แล้วจะยังอยู่ครบ
   * **ใช่**: ไฟล์เกมจะอยู่ใน APK และถูกคัดลอกลงโทรศัพท์เมื่อเปิดเกมครั้งแรก
     APK จึงมีขนาดใหญ่พอๆ กับตัวเกม
5. **คีย์ลงนาม**: สร้างขึ้นตอนสร้างครั้งแรก และเก็บไว้ใน `Documents\NFSU2 Android` ควรเก็บสำเนาไว้
   (แถวนี้มีปุ่มสำรองข้อมูลให้) Android จะติดตั้งอัปเดตที่ลงนามด้วยคีย์เดิมเท่านั้น ถ้าคีย์หาย
   คุณจะต้องถอนการติดตั้งเกมก่อนติดตั้งครั้งถัดไป
6. **ไอคอน**: ไอคอนของพอร์ต หรือไฟล์ PNG ของคุณเอง
7. **การวินิจฉัย**: การสร้างแบบที่เขียนบันทึกโดยละเอียดไว้ที่ `Download/NFSU2` ในโทรศัพท์ สำหรับรายงานบั๊ก

กด **สร้าง** แล้ว APK จะถูกบันทึกไว้ใน `Documents\NFSU2 Android` โปรแกรมสร้างจะตรวจหาเวอร์ชันใหม่ของตัวเอง
ทุกครั้งที่เปิด

### บนโทรศัพท์

* Android 10 ขึ้นไป แบบ 64 บิต (arm64-v8a) และ Vulkan 1.1 ขึ้นไป
* เมื่อเปิดครั้งแรก เกมจะขอสิทธิ์เข้าถึงไฟล์ทั้งหมด เพราะเกมอ่านข้อมูลจาก `nfsu2` ในที่เก็บข้อมูลภายใน
  และเก็บเซฟไว้ที่นั่นด้วย เซฟจึงไม่หายแม้จะติดตั้งแอปใหม่

### การควบคุมแบบสัมผัส

<p align="center">
<img src="../images/android_race_gameplay.png" alt="Racing with the touch overlay" width="420"/>
<img src="../images/android_controls_editor.png" alt="Layout editor" width="420"/>
</p>

* แป้นคันเร่งและเบรก: ลากนิ้วเลยขอบบนของแป้นคันเร่งเพื่อใช้ไนตรัส ระหว่างที่ไนตรัสทำงานจะมีเปลวไฟบนแป้น
* คันเกียร์ที่จะปรากฏเมื่อใช้เกียร์ธรรมดาและในการแข่งแดร็ก: ครึ่งบนเปลี่ยนเกียร์ขึ้น ครึ่งล่างเปลี่ยนเกียร์ลง
* แตะ HUD ของเกมได้โดยตรง: มินิแมปเปิดแผนที่โลก ไอคอนเข้าสถานที่พาเข้าไปยังสถานที่นั้น ซองจดหมายเปิดข้อความ
* ในเมนู ลูกศรซ้ายในหน้าเลือกรถและรายการอื่นๆ ก็ใช้แบบสัมผัสได้
* ตัวแก้ไขเลย์เอาต์: ย้ายปุ่มได้ทุกปุ่ม กำหนดขนาดได้ละเอียดถึงระดับพิกเซล ซ่อนปุ่มที่ไม่ใช้
  และบันทึกเลย์เอาต์พร้อมตั้งชื่อได้ มีสไตล์ Classic, Xbox และ PlayStation

### สร้างด้วยตัวเอง

โปรแกรมสร้างทำขั้นตอนเดียวกับสคริปต์ในรีโพนี้: `scripts/` เตรียมและแปลง `SPEED2.EXE`
ส่วน `android/` เป็นโปรเจกต์ Gradle (`gradlew assembleRelease`) ดูรายละเอียดของพอร์ตได้ที่
[docs/ANDROID_PORT.md](../ANDROID_PORT.md) และซอร์สโค้ดของโปรแกรมสร้างอยู่ใน `builder/`
(`cmake -S builder -B builder/build -A x64` จากนั้น `cmake --build builder/build --config Release`)

### เครดิต

* [codepdbh/nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled): การคอมไพล์ใหม่ รันไทม์ Android และตัวเปิดเกม
* [pcrecomp](https://github.com/sp00nznet/pcrecomp): ตัวคอมไพล์ใหม่แบบสแตติก ใช้ร่วมกับแพตช์ใน `patches/pcrecomp`
* [DXVK](https://github.com/doitsujin/dxvk): Direct3D 9 บน Vulkan
* [libadrenotools](https://github.com/bylaws/libadrenotools): ไดรเวอร์ GPU แบบกำหนดเองบน Adreno
* ฟอนต์ Barlow Condensed (SIL Open Font License)

### ข้อกฎหมาย

Need for Speed, Underground รวมถึงชื่อและเนื้อหาที่เกี่ยวข้องทั้งหมดเป็นของ Electronic Arts Inc. โปรเจกต์นี้
เป็นโปรเจกต์ไม่เป็นทางการและไม่แสวงหากำไร สำหรับผู้ที่เป็นเจ้าของเกม ไม่มีไบนารีของเกม เพลง วิดีโอ หรือโมเดลใดๆ
อยู่ในนี้ โปรแกรมสร้างทำงานกับสำเนาที่คุณจัดหาเองเท่านั้น โค้ดที่เขียนขึ้นสำหรับโปรเจกต์นี้เผยแพร่ภายใต้
MIT License ส่วนคอมโพเนนต์ของบุคคลที่สามใช้สัญญาอนุญาตของตนเอง
