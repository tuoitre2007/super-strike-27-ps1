# Super Strike 27 (PS1 Homebrew)

Game bóng đá 3D tự viết cho **PlayStation 1 (PS1)** bằng **PSn00bSDK v0.24** (C99 + GTE + SPU ADPCM + Dual PAD), kèm bộ cấu hình tối ưu cho **RetroArch (SwanStation / PCSX-ReARMed)** trên **Android TV Box (`arm64-v8a`, Android 10)**.

- **10 đội tuyển:** `VIE, THA, JPN, KOR, BRA, ARG, FRA, ESP, ENG, GER` (7v7)
- **4 độ khó:** `ROOKIE`, `AMATEUR`, `PRO`, `LEGEND`
- **Chế độ chơi:** Giao hữu / Giải đấu vòng tròn tính điểm (Cup 6 / 8 / 10 đội)
- **2 tay cầm:** Chơi 1 người vs AI hoặc người chơi 2 vào trực tiếp
- **100% homebrew tự viết** — không chứa ROM thương mại hay BIOS có bản quyền.

## Tải bản phát hành `v1.0.0`

Vào trang **[Releases → v1.0.0](https://github.com/tuoitre2007/super-strike-27-ps1/releases/tag/v1.0.0)** để tải trực tiếp:

- **`SuperStrike27.chd`** (~105 KB) — khuyến nghị cho **RetroArch (`SwanStation` / `PCSX-ReARMed`)** và **DuckStation** (1 file duy nhất, nén lossless đã verify SHA-1).
- **`SuperStrike27.bin` + `SuperStrike27.cue`** (~2.6 MB) — ảnh đĩa Mode2/2352 thô.
- **`SwanStation.opt`** — cấu hình 720p (`3x`) + PGXP + tắt kiểm tra vùng.
- **`PCSX-ReARMed.opt`** — cấu hình nhẹ 60 fps dự phòng.
- **`SuperStrike27.png`** — ảnh bìa 480×360.
- **`SuperStrike27_SHA256.txt`** — mã kiểm tra toàn vẹn SHA-256.

## Cài nhanh lên Android Box qua ADB (không cần máy tính)

1. Mở app **ADB Shell Terminal** trên điện thoại đã kết nối tới Android Box, chạy lệnh tạo thư mục + cấu hình + playlist + mở link tải `SuperStrike27.chd`:

```sh
am start -a android.intent.action.VIEW -d "https://github.com/tuoitre2007/super-strike-27-ps1/releases/download/v1.0.0/SuperStrike27.chd"
```

2. Sau khi trình duyệt / Downloader tải xong vào `/sdcard/Download/`, dán lệnh sau trong ADB Shell Terminal:

```sh
mkdir -p /sdcard/ROMs/PS1 /sdcard/ROMs/PSP /sdcard/RetroArch/system /sdcard/RetroArch/playlists /sdcard/RetroArch/config/SwanStation /sdcard/RetroArch/config/PCSX-ReARMed && mv /sdcard/Download/SuperStrike27.chd /sdcard/ROMs/PS1/SuperStrike27.chd && ls -lh /sdcard/ROMs/PS1
```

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
