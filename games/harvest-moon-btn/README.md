# Harvest Moon: Back to Nature Native Recompilation

Prototipe native recompilation untuk dump legal Harvest Moon: Back to Nature versi PlayStation 1. Target awal adalah Android API 21+ dengan backend ARMv7/ARM64 dan renderer OpenGL ES.

## Status saat ini

- BIN/CUE `MODE2/2352` berhasil diparse.
- PS-X EXE `SLES_027.81` berhasil ditemukan dan diekstrak.
- Metadata executable terdeteksi: text base `0x80010000`, entry `0x80011278`, text `339968` bytes.
- Decoder MIPS R3000A awal membaca `84992` word dan `120` mnemonic/pola opcode.
- Emitter menghasilkan `private/btn/gen/btn_recompiled.cpp` dan source tersebut berhasil dikompilasi sebagai object C++.
- GPU software prototype menyediakan VRAM PS1 `1024x512`, GP0/GP1 reset, parser paket GP0 untuk fill/rectangle/flat triangle/quad, Gouraud triangle/quad, primitive ABE non-textured `22h/2Ah/32h/3Ah`, textured triangle/quad, upload image ke VRAM, textured rectangle 4/8/16-bit, CLUT, texture page/window, draw area/offset, semi-transparency ABR mode 0–3 dalam pipeline RGB8, texture bit15 sebagai pemicu ABE, pipeline warna internal RGB8 untuk Gouraud dan texture modulation, matrix dithering 4x4 PS1 sebelum reduksi 24-bit ke 15-bit, texture modulation dengan `0x80` sebagai brightness 1.0 dan saturasi overbright, GP0(E6) mask bit, DMA upload, serta API rasterizer perspective-correct dengan reciprocal-w untuk jalur renderer modern. Paket GP0 asli tetap memakai affine mapping sesuai perilaku PS1.
- SPU prototype menyediakan 24 voice register, sample RAM, key-on/key-off, dan mixer PCM dasar; MMIO runtime kini meneruskan register key-on/key-off 24 voice.
- Unit test GPU/SPU berhasil dijalankan di host Linux.
- Runtime MIPS R3000A awal dapat memuat PS-X EXE, memetakan RAM PS1 2 MiB, menjalankan subset instruksi dengan branch-delay dasar, dan menghubungkan MMIO GP0/GP1 GPU serta register dasar SPU.
- Coverage diperluas dengan REGIMM, branch-likely, COP0 dasar, LWL/LWR/SWL/SWR, syscall shim, serta BIOS vector dispatcher A0/B0/C0 termasuk alias KSEG0.
- Backend CD-ROM dapat membaca image sektor 2048/2352, memvalidasi ISO9660 PVD, menelusuri directory, dan mengambil file untuk dipakai runtime.
- HLE BIOS memiliki file handle untuk FileOpen/FileSeek/FileRead/FileClose berbasis ISO9660 serta MMIO CD-ROM dasar pada `0x1F801800–0x1F801803` dengan Setloc/ReadN/data FIFO.
- Pengujian privat `SLES_027.81` berhasil menjalankan 1.000.000 langkah dengan runtime HLE tanpa trap.
- Pengujian BIN-mounted berhasil: image Mode2/2352 berisi 114.991 sektor, `SLES_027.81;1` dimuat langsung dari ISO9660, lalu runtime berjalan 1.000.000 langkah tanpa trap.
- Boot loop BIN-mounted 100.000.000 instruksi juga stabil tanpa trap; hardware trace mencatat GPU 1.688.700, timer 3.377.401, interrupt 12, CD-ROM MMIO 6, dan DMA CD-ROM 0.
- Trace BIOS/CD-ROM 10.000.000 instruksi mencatat BIOS A0 `0x13/0x39/0x3F/0x72`, B0 `0x19/0x3F/0x5B`, C0 `0x0A`, serta CD command `Getstat (0x01)` satu kali; IRQ CD-ROM sudah dipetakan ke I_STAT bit 2.
- BIOS call trace juga menyimpan vector, function ID, return PC, dan argumen A0–A3 untuk investigasi call site; pada boot loop ini belum ada FileOpen/FileRead/ReadN/DMA.
- Utility BIOS yang teramati kini menyimpan state minimal `InitHeap`, `SetCustomExitFromException`, `ChangeClearRCnt`, dan `ChangeClearPad`, serta memproses aman string `printf`/`std_out_puts`.
- Disassembly call-site terakhir menunjukkan loop menunggu status event/kernel di RAM sekitar `0x8006AC9E`; implementasi event queue, scheduler timer, dan interrupt delivery BIOS masih diperlukan sebelum jalur CD-ROM `Setloc/ReadN` aktif.
- Scheduler timer deterministik berbasis instruksi kini menaikkan counter timer dan VBlank `I_STAT`; trace 100.000.000 instruksi tetap tanpa trap dan berpindah ke PC `0x80032E20`, tetapi belum menghasilkan command CD-ROM sehingga delivery interrupt/event queue masih menjadi pekerjaan berikutnya.
- Delivery interrupt MIPS kini memeriksa `I_STAT & I_MASK`, COP0 Status IE/mask, dan vector `0x80000080` sebelum masuk exception; vector kosong tidak dipaksa sehingga boot tetap aman.
- HLE event BIOS B0 kini menyediakan `DeliverEvent`, `OpenEvent`, `CloseEvent`, `WaitEvent`, `TestEvent`, `EnableEvent`, `DisableEvent`, dan `UnDeliverEvent` dengan tabel handle 32 slot; trace game tetap tanpa call event sampai 10.000.000 instruksi.
- Completion CD-ROM kini memicu event hardware class `0xF0000003` untuk spec interrupted/acknowledged/completed/data-ready, sedangkan VBlank memicu class `0xF0000001`.
- Event mode callback `0x1000` kini memakai antrean dan frame MIPS: context register/HI/LO/PC disimpan, `$ra` diarahkan ke trampoline `0x800000BC`, callback guest dijalankan, lalu context dipulihkan saat callback melakukan `jr $ra`; uji sintetis VBlank berhasil kembali ke loop pemanggil tanpa trap.
- DMA channel CD-ROM kini mengangkat `I_STAT` bit 3 dan mengirim event class `0xF0000004` untuk interrupted/completed/data-ready setelah transfer FIFO berhasil.
- Dispatcher B0 diperbaiki agar fungsi event tidak tertelan oleh handler utility umum; uji callback VBlank sekarang benar-benar mengeksekusi callback guest (`gpu=1`) dan kembali ke loop. Executable asli masih belum membuka event atau mengeluarkan `Setloc/ReadN`, sehingga blocker berikutnya berada pada inisialisasi driver CD game.
- Trace MMIO 10.000.000 dan 100.000.000 instruksi menunjukkan executable membaca register flag CD-ROM offset `0x3` pada index 1 (hasil `0xE0` tanpa IRQ), lalu menulis request `0` pada index 0; belum ada enable mask, command, atau DMA. Pemetaan register kini mengikuti PSXSPX (parameter FIFO index 0, enable index 1/offset 2, flag/ack index 1/offset 3) dan ring trace MMIO tersedia untuk investigasi reset driver berikutnya.
- Unit test CD-ROM/ISO9660 dan runtime MIPS kembali lulus setelah handshake diperbaiki; executable asli masih belum mencapai write command `Setloc (0x02)`/`ReadN (0x06)` pada trace 100.000.000 instruksi.
- Smoke test runtime sintetis berhasil memverifikasi alur PS-X EXE → MIPS → GPU.
- Test komponen GPU/SPU, runtime MIPS, dan CD-ROM semuanya lulus setelah perluasan GP0 dan MMIO SPU.

## Menjalankan pipeline

Dump tidak boleh masuk Git. Letakkan BIN/CUE di `private/btn/input/` dan pastikan CUE menunjuk nama BIN yang benar.

```bash
python3 tools/psx_disc.py \
  private/btn/input/game.cue \
  --out private/btn/analysis

python3 tools/mips_recompiler.py \
  private/btn/analysis/SLES_027.81.text.bin \
  --base 0x80010000 \
  --entry 0x80011278 \
  --out private/btn/gen/btn_recompiled.cpp \
  --report private/btn/analysis/recompiler_report.json
```

Untuk smoke test emitter di Linux:

```bash
g++ -std=c++20 -O0 -c private/btn/gen/btn_recompiled.cpp -o /tmp/btn_recompiled.o
```

Untuk test runtime MIPS dan integrasi GPU/SPU tanpa dump game:

```bash
g++ -std=c++20 -O2 -Wall -Wextra \
  games/harvest-moon-btn/src/ps1_gpu.cpp \
  games/harvest-moon-btn/src/ps1_cdrom.cpp \
  games/harvest-moon-btn/src/ps1_spu.cpp \
  games/harvest-moon-btn/src/ps1_runtime.cpp \
  games/harvest-moon-btn/src/ps1_runtime_test.cpp \
  -o /tmp/ps1_runtime_test
/tmp/ps1_runtime_test

# Test CD-ROM/ISO9660 tanpa dump game
g++ -std=c++20 -O2 -Wall -Wextra \
  games/harvest-moon-btn/src/ps1_cdrom.cpp \
  games/harvest-moon-btn/src/ps1_cdrom_test.cpp \
  -o /tmp/ps1_cdrom_test
/tmp/ps1_cdrom_test
```

## Batas MVP

Emitter saat ini adalah fondasi decoder/codegen, bukan game yang sudah playable. Beberapa hal yang masih wajib dibuat:

- MIPS exception/COP0 dan branch-delay yang sepenuhnya akurat.
- Pengujian full boot dengan CD-ROM mounted, DMA timing, interrupt, dan asset streaming masih perlu dilanjutkan.
- COP0 dan GTE/geometry operations.
- BIOS CD-ROM/file/interrupt yang lengkap; saat ini tersedia dispatcher A0/B0/C0 dan syscall shim untuk bring-up.
- DMA scheduling penuh/interrupt, GPU rasterizer lengkap, SPU ADPCM/reverb, controller, memory card.
- CFG/function discovery agar data table tidak dianggap sebagai instruksi.
- Runtime memory map dan loader Android.
- OpenGL ES renderer dan audio backend.
- Save state, cheat engine, mod patch layer, dan launcher.

Instruksi yang belum didukung sengaja menghasilkan trap eksplisit agar tidak terjadi silent corruption.

## Android 5+

API minimum dirancang untuk 21. Vulkan tidak dijadikan persyaratan; backend pertama akan memakai OpenGL ES 2.0 dengan opsi ES 3.x. Untuk kompatibilitas perangkat lama, build perlu menyediakan `armeabi-v7a`; `arm64-v8a` menjadi ABI tambahan.

## Data dan legalitas

BIN/CUE, BIOS, generated code, shader/cache, dan asset hasil ekstraksi tetap lokal di `private/`. Repository hanya berisi tools dan source runtime generik. Jangan commit dump game, BIOS, keys, atau mod berhak cipta.
