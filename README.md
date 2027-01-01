# Super Strike 27 (PS1 Homebrew)

Game bóng đá 3D tự viết cho **PlayStation 1 (PS1)** bằng **PSn00bSDK v0.24** (C99 + GTE + SPU ADPCM + Dual PAD), kèm bộ cấu hình tối ưu cho **RetroArch (SwanStation / PCSX-ReARMed)** trên **Android TV Box (`arm64-v8a`, Android 10)**.

- **10 đội tuyển:** `VIE, THA, JPN, KOR, BRA, ARG, FRA, ESP, ENG, GER` (7v7)
- **4 độ khó:** `ROOKIE`, `AMATEUR`, `PRO`, `LEGEND`
- **Chế độ chơi:** Giao hữu / Giải đấu vòng tròn tính điểm (Cup 6 / 8 / 10 đội)
- **2 tay cầm:** Chơi 1 người vs AI hoặc người chơi 2 vào trực tiếp
- **100% homebrew tự viết** — không chứa ROM thương mại hay BIOS có bản quyền.

## Tải trực tiếp (`v1.0.0`)

Tất cả file build sẵn nằm trong thư mục **[`release/`](release/)**:

- **`SuperStrike27.chd`** (~105 KB) — khuyến nghị cho **RetroArch (`SwanStation` / `PCSX-ReARMed`)** và **DuckStation** (1 file duy nhất, nén lossless đã verify SHA-1):
  `https://raw.githubusercontent.com/tuoitre2007/super-strike-27-ps1/main/release/SuperStrike27.chd`
- **`SuperStrike27.bin`** (~2.6 MB) + **`SuperStrike27.cue`** — ảnh đĩa Mode2/2352 thô:
  `https://raw.githubusercontent.com/tuoitre2007/super-strike-27-ps1/main/release/SuperStrike27.bin`
  `https://raw.githubusercontent.com/tuoitre2007/super-strike-27-ps1/main/release/SuperStrike27.cue`
- **`SwanStation.opt`** — cấu hình 720p (`3x`) + PGXP + tắt kiểm tra vùng.
- **`PCSX-ReARMed.opt`** — cấu hình nhẹ 60 fps dự phòng.
- **`SuperStrike27.png`** — ảnh bìa 480×360.
- **`SuperStrike27_SHA256.txt`** — mã kiểm tra toàn vẹn SHA-256.

## Cài nhanh lên Android Box qua ADB (không cần máy tính)

1. Mở app **ADB Shell Terminal** trên điện thoại đã kết nối tới Android Box, chạy lệnh mở link tải thẳng `SuperStrike27.chd` trên trình duyệt / Downloader của box:

```sh
am start -a android.intent.action.VIEW -d "https://raw.githubusercontent.com/tuoitre2007/super-strike-27-ps1/main/release/SuperStrike27.chd"
```

2. Sau khi box tải xong vào `/sdcard/Download/`, dán lệnh tạo cấu hình RetroArch + playlist + chuyển file vào `/sdcard/ROMs/PS1/` (xem lệnh 1 dòng đầy đủ trong hướng dẫn).

3. Mở **RetroArch** → tải core **`SwanStation`** *(hoặc `PCSX ReARMed` nếu máy yếu)* → mở playlist **`Football - Android Box`** (hoặc `Load Content` → `/sdcard/ROMs/PS1/SuperStrike27.chd`).

Xem hướng dẫn chi tiết tại [`android_box/HUONG_DAN_ANDROID_BOX.md`](android_box/HUONG_DAN_ANDROID_BOX.md).

## Tự build từ mã nguồn

Yêu cầu: **PSn00bSDK v0.24** (`mipsel-none-elf-gcc`, `mkpsxiso`), `cmake`, `ninja`.

```bash
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PSN00BSDK/lib/libpsn00b/cmake/sdk.cmake
cmake --build build
```

Test mô phỏng vật lý / giải đấu trên máy tính:

```bash
gcc -O2 -Wall -Wextra -Isrc tests/test_sim.c src/sim_core.c src/teams.c -o build/test_sim && ./build/test_sim
```
