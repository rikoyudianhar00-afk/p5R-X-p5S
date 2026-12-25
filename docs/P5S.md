# Persona 5 Strikers target

Target `p5s` adalah scaffold multi-game untuk menambahkan Persona 5 Strikers tanpa mencampurkan hook dan asumsi Persona 5 Royal.

## Status

Saat ini target menyediakan:

- `games/p5s/game.cpp` dengan `nx::game::Info` dan lifecycle hooks kosong.
- Manifest Android terpisah dengan package `io.github.persona5recomp.p5s`.
- Pemilihan target melalui `-DNX_GAME=p5s` atau `android/build_apk.sh --game p5s`.
- Runtime bersama yang tetap menangani memory, kernel, input, audio, dan Vulkan/NVN.

Target ini **belum dapat boot** karena belum ada generated code, import pipeline, shader set, dan glue P5S yang berasal dari dump P5S. Jangan mengisi title ID atau offset dengan tebakan.

## Tahap berikutnya

1. Analisis dump P5S versi Switch yang dipilih dan catat title ID, build ID, modul ExeFS, SDK, serta import yang dipakai.
2. Jalankan recompiler untuk `main` dan `sdk`, lalu ukur fungsi yang gagal diemisi.
3. Verifikasi renderer: apakah jalur NVN dan format shader dapat dipakai langsung oleh backend bersama atau perlu adapter P5S.
4. Tambahkan importer P5S dan shader preparation sebagai target terpisah; jangan mengaktifkan `p5rimport` untuk P5S.
5. Implementasikan lifecycle hooks, service gaps, input mapping, audio/movie behaviour, dan path save P5S secara bertahap.
6. Tambahkan launcher hanya setelah format data dan version checks P5S sudah stabil.

## Data lokal

Kode hasil recompilation, shader, keys, firmware, dan game dump harus tetap berada di `private/p5s/` atau lokasi lokal yang tidak dikomit. Hanya source code generik dan glue yang boleh masuk repository.

Contoh konfigurasi setelah data P5S tersedia:

```sh
cmake -S . -B private/p5s/build -G Ninja \
  -DNX_GAME=p5s \
  -DNX_GEN_DIR="$PWD/private/p5s/gen"
ninja -C private/p5s/build p5s
```

Untuk Android, gunakan `android/build_apk.sh --game p5s` setelah importer, generated code, dan kebutuhan shader target sudah tersedia.
