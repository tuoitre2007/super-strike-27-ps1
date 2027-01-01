# Hướng dẫn tối ưu & cài game bóng đá lên Android Box (Android 10 `arm64-v8a`)

Tài liệu này được tinh chỉnh đúng theo thông số đầu Android Box bạn vừa gửi:
- **Hệ điều hành / CPU:** Android 10, **`arm64-v8a`** (64-bit)
- **RAM:** **~4 GB** (`3954 MB` tổng; trống `~1.4 GB` trước khi dọn nền; Swap `1977 MB`)
- **Bộ nhớ trong (`/data`):** `53 GB`, **còn trống `48 GB`** (rất dư dả — mỗi game PS1 nén `.chd` chỉ ~300–400 MB!)
- **Tình trạng hiện tại:** Thiếu `curl`/`wget` trong shell Android nên lệnh tải trực tiếp trên box báo `THIEU_CURL_WGET`, và kết nối ADB trên app điện thoại hay ngắt (`connect() must be called first`).

---

## 1. Vì sao nên chạy script ADB từ máy tính (Windows / Linux / macOS)?

Thay vì tải từng link thủ công bằng trình duyệt TV (`com.coccoc.trinhduyet_tv`) rồi bấm cài từng cái:
- Script [adb_setup_android_box.ps1](adb_setup_android_box.ps1) (Windows) hoặc [adb_setup_android_box.sh](adb_setup_android_box.sh) (Linux/macOS):
  1. Tự **kết nối lại ADB có retry** (hết lỗi `connect() must be called first`).
  2. Kiểm tra chính xác **mã chip (`ro.board.platform`)**, **driver Vulkan** (`pm list features | grep vulkan`), RAM và bộ nhớ.
  3. Tùy chọn **`-InstallApks` / `--install-apks`**: tải trực tiếp APK chính thức **trên PC** rồi cài bằng `adb install -r` (có kiểm tra SHA-256 cho `LauncherTV-2.0.2.apk` — khắc phục triệt để lỗi `THIEU_CURL_WGET`).
  4. Tạo cây thư mục sạch: `/sdcard/ROMs/PS1/`, `/sdcard/ROMs/PSP/`, `/sdcard/RetroArch/system/`, `/sdcard/RetroArch/playlists/`.
  5. Đẩy cấu hình tối ưu **SwanStation 720p (`3x` + PGXP)** + fallback **PCSX-ReARMed 60fps** + playlist **`Football - Android Box.lpl`** + game **`SuperStrike27.chd`** (105 KB!) và **`WE2002_M15_Mod.chd`** (nếu bạn đã build xong).

> **Lưu ý bản quyền:** Gói này **không** đính kèm ROM/ISO thương mại, BIOS PS1 hay file `.apk` biên dịch sẵn. Bạn tự dùng bản dump *Winning Eleven 2002* hợp pháp (và BIOS máy của bạn nếu muốn dùng thay OpenBIOS).

---

## 2. Chạy nhanh 3 bước trên Windows

### Bước 1: Build bản WE2002 Mod nén `.chd` (tùy chọn nén)
1. Giải nén `AndroidBox_Football_Pack_v2.zip`.
2. Chép bản dump hợp pháp **`WE2002.bin`** vào `we2002_mod_kit/input/` và các file **`.ppf`** đã chọn từ folder *Mr Bodliviy* vào `we2002_mod_kit/patches/`.
3. Chạy:
   - Nhấp đúp `we2002_mod_kit\RUN_ME_WINDOWS.bat` để tạo `.bin` + `.cue` + **`Football - Android Box.lpl`**.
   - *(Khuyên dùng để gọn 1 file duy nhất)*: Nếu máy có `chdman` (nằm trong bộ MAME tools — chép `chdman.exe` vào `we2002_mod_kit/tools/` hoặc thêm vào `PATH`), chạy:
     ```bat
     python build_we2002_pack.py --chd
     ```
     File `.chd` lossless giảm dung lượng ~45–50%, **không bao giờ lo lệch tên `.bin`/`.cue`**, chạy mượt trên cả RetroArch (`SwanStation` / `PCSX-ReARMed`) lẫn DuckStation!

### Bước 2: Đẩy toàn bộ lên Android Box qua Wi-Fi ADB
1. Trên TV Box: bật **Developer Options → USB/Network Debugging**. Xem địa chỉ IP LAN (ví dụ `192.168.1.50`).
2. Trên Windows (cần `adb` trong `PATH` — từ *Android SDK Platform Tools*):
   - Nhấp đúp **`android_box\RUN_ANDROID_SETUP_WINDOWS.bat`** (hoặc chạy với cờ nâng cao):
     ```bat
     RUN_ANDROID_SETUP_WINDOWS.bat -BoxIp 192.168.1.50 -InstallApks -ApplyTweaks
     ```
   - *(Linux/macOS)*: `./android_box/adb_setup_android_box.sh --ip 192.168.1.50 --install-apks --apply-tweaks`
3. Chấp nhận thông báo **"Allow debugging"** trên màn hình TV.

### Bước 3: Mở RetroArch & tải Core (chỉ 1 lần)
1. Mở **RetroArch** (`com.retroarch.aarch64`) → **Online Updater → Core Downloader**:
   - Tải **`Sony - PlayStation (SwanStation)`** *(ưu tiên — hình đẹp nhất 720p `3x` + PGXP)*
   - Tải thêm **`Sony - PlayStation (PCSX ReARMed)`** *(dự phòng — nhẹ nhất, 60 fps ổn định nếu chip TV box yếu hoặc driver Vulkan lỗi)*.
2. Vào **Settings → Drivers → Video**:
   - Đọc kết quả dòng `Vulkan:` do script vừa in ra. Nếu có Vulkan tốt: giữ `vulkan` (hoặc thử profile `SwanStation_1080p_Vulkan.opt` bằng cờ `-Use1080pVulkan`).
   - Nếu mở game bị **màn hình đen / văng**: đổi về **`glcore`** hoặc **`gl`** — hoặc chọn core **PCSX-ReARMed**.
3. Chọn playlist **`Football - Android Box`** ở menu chính RetroArch:
   - Có sẵn **`Super Strike 27`** (bản homebrew `.chd` 105 KB để test tay cầm ngay lập tức).
   - Có **`WE2002 M15 Mod`** ngay sau khi bạn chạy `we2002_mod_kit`.

---

## 3. Lưu ý tối ưu riêng cho chiếc box này

- **RAM đang dùng nền cao (`2528 / 3954 MB`):** Trên log bạn gửi còn giữ `com.cetusplay.remoteservice`, `com.quang.monstertv`, `com.monster.monstertv`, `com.rophim.android.tv`, `com.cloudflare.onedotonedotonedotone`, `org.courville.nova`. Khi chơi game, nên Force Stop hoặc tắt tự khởi động app nặng không dùng tới (đặc biệt `CetusPlay` nếu bạn đã dùng remote/tay cầm khác).
- **2 tay cầm trên Android TV Box:**
  - Cấu hình `SwanStation.opt` và `PCSX-ReARMed.opt` đã bật sẵn `AnalogDPadInDigitalMode = true` và **tắt rung** (`enable_device_vibration = "false"` trong `retroarch_android_tips.cfg`) để tránh lỗi tay cầm rẻ bị trôi analog hoặc Android TV Box nghẽn rung vào motor ảo không tồn tại.
  - Vào RetroArch **Settings → Input → RetroPad Binds → Port 1 / Port 2** kiểm tra đúng 2 tay cầm khác nhau trước khi vào trận.
- **Lưu ý về PPSSPP 1.20.4:** Xem file [ppsspp/ppsspp_tvbox_720p.txt](ppsspp/ppsspp_tvbox_720p.txt). Lưu ý game bóng đá PSP vốn là 1 người/1 màn hình (chỉ đá 2 người qua Ad-Hoc 2 máy), nên **đá 2 người chung 1 TV thì PS1 RetroArch (`WE2002 Mod` / `Super Strike 27`) vẫn là tối ưu nhất!**
