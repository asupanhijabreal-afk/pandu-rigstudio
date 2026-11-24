# Pandu RigStudio

Aplikasi auto-rig dan animasi karakter 3D untuk Windows dan Android. Masukkan model, pasang beberapa penanda, lalu uji dan ekspor hasil rig-nya. Aplikasi berjalan offline.

> **Status: alpha.** Aplikasi masih dalam pengujian. Simpan cadangan file model Anda, dan harap maklum jika ada fitur yang berubah atau belum stabil.

[English](#english)

## Unduh

Ambil versi terbaru di halaman **[Releases](https://github.com/piterpicek/pandu-rigstudio/releases)**.

| Platform | File | Kebutuhan |
|---|---|---|
| Windows | `PanduRigStudio-*-Windows-x64.zip` | Windows 64-bit, OpenGL 3.3 |
| Android | `PanduRigStudio-*-Android-arm64.apk` | Android 8.0+, ARM 64-bit, OpenGL ES 3.0 |

**Windows:** ekstrak seluruh isi ZIP, lalu jalankan `PanduRigStudio.exe`. Windows SmartScreen dapat menampilkan peringatan karena aplikasi alpha ini belum memiliki sertifikat penerbit.

**Android:** unduh APK, izinkan pemasangan dari sumber tersebut, lalu pasang.

## Fitur

- Impor FBX, GLB/glTF, OBJ, atau ZIP berisi model dan tekstur
- 29 template skeleton untuk manusia, hewan, makhluk, dan objek
- 529 gerakan siap uji
- Auto-rig dengan penanda, simetri, dan weight paint
- Pembuat animasi berbasis keyframe
- Ekspor ZIP berisi GLB, FBX, atau OBJ
- Antarmuka Bahasa Indonesia dan Inggris

## Bantu lewat feedback

Masukan Anda menentukan arah proyek ini:

- **[Laporkan bug](https://github.com/piterpicek/pandu-rigstudio/issues/new?template=bug_report.yml)** jika ada yang rusak atau hasil rig salah.
- **[Kirim saran](https://github.com/piterpicek/pandu-rigstudio/issues/new?template=feedback.yml)** untuk fitur atau pengalaman pemakaian.

Jangan unggah model yang tidak boleh Anda bagikan ke publik. Lampiran di Issues dapat dilihat semua orang.

## Build dari source

Butuh Node.js dan MinGW-w64 g++ 14+ untuk Windows. Untuk Android, butuh JDK 17 dan Android SDK dengan `platforms;android-34`, `build-tools;34.0.0`, serta `ndk;27.2.12479018`.

```
node build.mjs
node build-android.mjs
```

Hasil build berada di folder `build/`. Tanpa release key, APK ditandatangani dengan debug key lokal.

## Lisensi

Lihat [LICENSE](LICENSE), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), dan [data/LICENSES-DATA.md](data/LICENSES-DATA.md).

---

## English

Pandu RigStudio is an offline 3D character auto-rigging and animation app for Windows and Android. Import a model, place a few markers, then test and export the rig.

**This is an alpha.** Keep backups of your models and expect changes.

- **Download:** see [Releases](https://github.com/piterpicek/pandu-rigstudio/releases). On Windows, extract the whole ZIP and run `PanduRigStudio.exe`. On Android, install the APK (Android 8.0+, ARM 64-bit).
- **Feedback:** [report a bug](https://github.com/piterpicek/pandu-rigstudio/issues/new?template=bug_report.yml) or [share a suggestion](https://github.com/piterpicek/pandu-rigstudio/issues/new?template=feedback.yml). Issue attachments are public, so only share models you are allowed to share.
- **Build:** run `node build.mjs` for Windows or `node build-android.mjs` for Android.
