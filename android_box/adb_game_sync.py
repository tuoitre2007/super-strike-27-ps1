#!/usr/bin/env python3
"""
Trình tự động tải (trên PC) và đẩy game PS1/PSP qua ADB lên Android Box.

Tại sao chạy trên PC thay vì tải trong shell Android Box?
- Shell Android 10 trên TV Box thường thiếu curl/wget (lỗi THIEU_CURL_WGET).
- Chạy qua Python trên PC giúp tải nhanh, kiểm tra SHA-256, retry kết nối ADB
  (khắc phục lỗi 'connect() must be called first') và tự tạo playlist RetroArch.

Lưu ý bản quyền:
- KHÔNG tích hợp hay tải ROM/ISO thương mại có bản quyền từ web lậu.
- Chỉ hỗ trợ file nội bộ (homebrew / bản sao lưu hợp pháp của bạn) hoặc
  link HTTPS trực tiếp do bạn tự cung cấp (homebrew miễn phí / server cá nhân).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_MANIFEST = SCRIPT_DIR / "games_list.json"
DOWNLOAD_DIR = SCRIPT_DIR / "downloaded_games"
ALLOWED_EXTS = {
    "ps1": {".chd", ".cue", ".bin", ".pbp", ".iso", ".img", ".m3u"},
    "psp": {".iso", ".cso", ".chd", ".pbp"},
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(4 * 1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def find_adb(explicit: str | None = None) -> str:
    if explicit:
        return explicit
    found = shutil.which("adb")
    if found:
        return found
    for cand in (SCRIPT_DIR / "adb.exe", SCRIPT_DIR / "platform-tools" / "adb.exe"):
        if cand.is_file():
            return str(cand)
    raise FileNotFoundError(
        "Không tìm thấy lệnh 'adb'. Hãy tải Android SDK Platform Tools "
        "(https://developer.android.com/tools/releases/platform-tools), giải nén và "
        "thêm vào PATH (hoặc chép adb.exe vào cùng thư mục android_box/)."
    )


def run_adb(adb_bin: str, args: list[str], *, check: bool = True, timeout: int = 300) -> subprocess.CompletedProcess[str]:
    cmd = [adb_bin, *args]
    return subprocess.run(cmd, capture_output=True, text=True, check=check, timeout=timeout)


def normalize_ip(raw_ip: str) -> str:
    ip = raw_ip.strip()
    if not ip:
        raise ValueError("Chưa nhập địa chỉ IP Android Box.")
    if ":" not in ip:
        ip = f"{ip}:5555"
    return ip


def connect_adb(adb_bin: str, target: str, retries: int = 3) -> None:
    for attempt in range(1, retries + 1):
        print(f"[ADB] Đang kết nối tới {target} (lần {attempt}/{retries})...")
        conn = run_adb(adb_bin, ["connect", target], check=False, timeout=20)
        msg = (conn.stdout + " " + conn.stderr).strip()
        if msg:
            print(f"      {msg}")
        state = run_adb(adb_bin, ["-s", target, "get-state"], check=False, timeout=10)
        if state.returncode == 0 and "device" in state.stdout:
            print(f"[ADB] Kết nối thành công tới {target}")
            return
        time.sleep(2)
    raise RuntimeError(
        f"Không kết nối được tới {target}. Kiểm tra đã bật USB/Network Debugging "
        "và đã bấm 'Allow debugging' trên màn hình TV chưa."
    )


def download_file(url: str, dest: Path, expected_sha256: str = "") -> Path:
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme not in ("http", "https"):
        raise ValueError(f"Chỉ hỗ trợ URL http/https, nhận được: {url}")

    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = dest.with_suffix(dest.suffix + ".part")

    print(f"[TẢI] {url}")
    print(f"   -> {dest}")

    req = urllib.request.Request(url, headers={"User-Agent": "AndroidBoxGameSync/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            total = int(resp.headers.get("Content-Length") or 0)
            downloaded = 0
            last_pct = -1
            with tmp_path.open("wb") as out:
                while True:
                    chunk = resp.read(256 * 1024)
                    if not chunk:
                        break
                    out.write(chunk)
                    downloaded += len(chunk)
                    if total > 0:
                        pct = int(downloaded * 100 / total)
                        if pct >= last_pct + 10 or pct == 100:
                            last_pct = pct
                            print(f"      {pct:3d}% ({downloaded / (1024 * 1024):.1f}/{total / (1024 * 1024):.1f} MiB)")
    except urllib.error.URLError as exc:
        tmp_path.unlink(missing_ok=True)
        raise RuntimeError(f"Tải thất bại ({url}): {exc}") from exc

    if expected_sha256:
        actual = sha256_file(tmp_path).lower()
        want = expected_sha256.strip().lower()
        if actual != want:
            tmp_path.unlink(missing_ok=True)
            raise RuntimeError(f"Sai mã SHA-256 cho {dest.name}: cần {want}, nhận {actual}")
        print("      SHA-256 OK")

    tmp_path.replace(dest)
    return dest


def parse_cue_bins(cue_path: Path) -> list[Path]:
    """Đọc các file .bin được tham chiếu bên trong file .cue để đẩy kèm đầy đủ."""
    text = cue_path.read_text(encoding="utf-8", errors="replace")
    bins: list[Path] = []
    for match in re.finditer(r'FILE\s+"([^"]+)"\s+BINARY', text, flags=re.IGNORECASE):
        cand = cue_path.parent / match.group(1)
        if cand.is_file():
            bins.append(cand)
    return bins


def resolve_local_entry(entry: dict[str, Any], base_dir: Path) -> Path | None:
    for key in ("path", "alt_path"):
        rel = entry.get(key)
        if not rel:
            continue
        p = Path(rel)
        if not p.is_absolute():
            p = (base_dir / p).resolve()
        if p.is_file():
            return p
    return None


def safe_filename_from_url(url: str, system: str) -> str:
    name = Path(urllib.parse.unquote(urllib.parse.urlparse(url).path)).name
    if not name or "." not in name:
        ext = ".chd" if system == "ps1" else ".iso"
        name = f"game_{system}{ext}"
    return name


def build_playlist_json(ps1_entries: list[tuple[str, str]], android_ps1_dir: str, db_name: str) -> str:
    # RetroArch trên Android luôn dùng đường dẫn chuẩn /storage/emulated/0/...
    ra_dir = android_ps1_dir.replace("/sdcard", "/storage/emulated/0").rstrip("/")
    items = [
        {
            "path": f"{ra_dir}/{filename}",
            "label": label,
            "core_path": "DETECT",
            "core_name": "DETECT",
            "crc32": "00000000|crc",
            "db_name": db_name,
        }
        for filename, label in ps1_entries
    ]
    payload = {
        "version": "1.5",
        "default_core_path": "DETECT",
        "default_core_name": "DETECT",
        "label_display_mode": 0,
        "right_thumbnail_mode": 0,
        "left_thumbnail_mode": 0,
        "sort_mode": 0,
        "items": items,
    }
    return json.dumps(payload, indent=2, ensure_ascii=False) + "\n"


def push_file_adb(adb_bin: str, target: str, local_file: Path, remote_dir: str, *, dry_run: bool) -> str:
    remote_path = f"{remote_dir.rstrip('/')}/{local_file.name}"
    size_mb = local_file.stat().st_size / (1024 * 1024)
    print(f"[PUSH] {local_file.name} ({size_mb:.2f} MiB) -> {remote_path}")
    if dry_run:
        return remote_path
    proc = run_adb(adb_bin, ["-s", target, "push", str(local_file), remote_path], check=False, timeout=1800)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise RuntimeError(f"adb push thất bại cho {local_file.name}: {detail}")
    return remote_path


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Tải game homebrew/backup hợp pháp trên PC rồi đẩy tự động qua ADB lên Android Box (PS1/PSP)."
    )
    parser.add_argument("--ip", type=str, default="", help="IP Android Box (vd: 192.168.1.50 hoặc 192.168.1.50:5555).")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST, help="File JSON danh sách game (mặc định: games_list.json).")
    parser.add_argument("--add-url", action="append", default=[], help="Thêm link HTTPS trực tiếp để tải & đẩy (có thể lặp nhiều lần).")
    parser.add_argument("--system", choices=("ps1", "psp"), default="ps1", help="Hệ máy cho --add-url / --add-file (mặc định: ps1).")
    parser.add_argument("--add-file", action="append", default=[], help="Thêm file game nội bộ để đẩy thẳng lên box.")
    parser.add_argument("--no-download", action="store_true", help="Bỏ qua mục source='url', chỉ đẩy file nội bộ.")
    parser.add_argument("--dry-run", action="store_true", help="Chỉ kiểm tra danh sách và in kế hoạch, không tải hay đẩy thật.")
    parser.add_argument("--adb", type=str, default=None, help="Đường dẫn tới adb/adb.exe nếu không có trong PATH.")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)

    if not args.manifest.is_file():
        print(f"[LỖI] Không tìm thấy file manifest: {args.manifest}", file=sys.stderr)
        return 1

    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    paths = manifest.get("android_paths", {})
    ps1_dir = paths.get("ps1", "/sdcard/ROMs/PS1")
    psp_dir = paths.get("psp", "/sdcard/ROMs/PSP")
    playlists_dir = paths.get("retroarch_playlists", "/sdcard/RetroArch/playlists")
    playlist_name = paths.get("playlist_name", "Football - Android Box.lpl")
    base_dir = args.manifest.resolve().parent

    entries: list[dict[str, Any]] = list(manifest.get("games", []))
    for u in args.add_url:
        entries.append(
            {
                "name": safe_filename_from_url(u, args.system),
                "system": args.system,
                "source": "url",
                "url": u,
                "filename": safe_filename_from_url(u, args.system),
                "label": Path(safe_filename_from_url(u, args.system)).stem,
                "enabled": True,
            }
        )
    for fp in args.add_file:
        p = Path(fp).expanduser().resolve()
        entries.append(
            {
                "name": p.name,
                "system": args.system,
                "source": "local",
                "path": str(p),
                "label": p.stem,
                "enabled": True,
            }
        )

    print("=" * 68)
    print("  ADB GAME SYNC — TẢI TRÊN PC & ĐẨY QUA ADB (PS1 RetroArch / PPSSPP)")
    print("=" * 68)

    # Chuẩn bị danh sách file cần đẩy
    plan: list[tuple[str, Path, str]] = []  # (system, local_path, label)
    pending_urls: list[dict[str, Any]] = []
    for entry in entries:
        if not entry.get("enabled", True):
            continue
        system = str(entry.get("system", "ps1")).lower()
        if system not in ALLOWED_EXTS:
            print(f"[BỎ QUA] Hệ máy không hỗ trợ '{system}': {entry.get('name')}")
            continue
        source = str(entry.get("source", "local")).lower()
        label = str(entry.get("label") or entry.get("name") or "Game")

        if source == "local":
            local_path = resolve_local_entry(entry, base_dir)
            if local_path is None:
                if entry.get("optional"):
                    print(f"[THÔNG TIN] Bỏ qua mục tùy chọn chưa có file: {entry.get('name')}")
                    continue
                print(f"[CẢNH BÁO] Không tìm thấy file nội bộ cho: {entry.get('name')}")
                continue
            if local_path.suffix.lower() not in ALLOWED_EXTS[system]:
                print(f"[BỎ QUA] Định dạng {local_path.suffix} không phù hợp với {system.upper()}: {local_path.name}")
                continue
            plan.append((system, local_path, label))
        elif source == "url":
            if args.no_download:
                print(f"[BỎ QUA] Đang bật --no-download: {entry.get('name')}")
                continue
            url = str(entry.get("url", "")).strip()
            if not url or "example.com/" in url:
                print(f"[BỎ QUA] Link mẫu chưa thay đổi: {entry.get('name')}")
                continue
            pending_urls.append(entry)
        else:
            print(f"[BỎ QUA] Kiểu source không hợp lệ '{source}': {entry.get('name')}")

    if not plan and not pending_urls:
        print("[THÔNG TIN] Không có game nào sẵn sàng để tải hoặc đẩy.")
        return 0

    # Kết nối ADB (trừ khi dry-run)
    adb_bin = ""
    target = ""
    if not args.dry_run:
        try:
            adb_bin = find_adb(args.adb)
            raw_ip = args.ip or input("Nhập IP Android Box (vd 192.168.1.50): ").strip()
            target = normalize_ip(raw_ip)
            connect_adb(adb_bin, target)
            run_adb(adb_bin, ["-s", target, "shell", f"mkdir -p '{ps1_dir}' '{psp_dir}' '{playlists_dir}'"])
            df = run_adb(adb_bin, ["-s", target, "shell", "df -h /data | tail -n 1"], check=False)
            if df.stdout.strip():
                print(f"[BOX] Bộ nhớ /data: {df.stdout.strip()}")
        except (FileNotFoundError, ValueError, RuntimeError, EOFError) as exc:
            print(f"[LỖI] {exc}", file=sys.stderr)
            return 1

    # Tải các URL hợp pháp trên PC (nếu không dry-run)
    for entry in pending_urls:
        system = str(entry.get("system", "ps1")).lower()
        url = str(entry["url"]).strip()
        filename = str(entry.get("filename") or safe_filename_from_url(url, system))
        dest = DOWNLOAD_DIR / system / filename
        label = str(entry.get("label") or Path(filename).stem)
        if args.dry_run:
            print(f"[DRY-RUN TẢI] {url} -> {dest}")
            plan.append((system, dest, label))
            continue
        try:
            downloaded = download_file(url, dest, expected_sha256=str(entry.get("sha256", "")))
        except (ValueError, RuntimeError) as exc:
            print(f"[LỖI] {exc}", file=sys.stderr)
            return 1
        plan.append((system, downloaded, label))

    # Đẩy từng game lên Android Box
    ps1_playlist_items: list[tuple[str, str]] = []
    for system, local_path, label in plan:
        remote_dir = ps1_dir if system == "ps1" else psp_dir
        try:
            if local_path.suffix.lower() == ".cue" and local_path.is_file():
                for bin_file in parse_cue_bins(local_path):
                    push_file_adb(adb_bin, target, bin_file, remote_dir, dry_run=args.dry_run)
            push_file_adb(adb_bin, target, local_path, remote_dir, dry_run=args.dry_run)
            if system == "ps1":
                ps1_playlist_items.append((local_path.name, label))
        except RuntimeError as exc:
            print(f"[LỖI] {exc}", file=sys.stderr)
            return 1

    # Cập nhật playlist RetroArch cho PS1
    if ps1_playlist_items:
        pl_text = build_playlist_json(ps1_playlist_items, ps1_dir, playlist_name)
        tmp_pl = DOWNLOAD_DIR / playlist_name
        tmp_pl.parent.mkdir(parents=True, exist_ok=True)
        tmp_pl.write_text(pl_text, encoding="utf-8")
        print(f"[PLAYLIST] Cập nhật {playlist_name} ({len(ps1_playlist_items)} game PS1)")
        if not args.dry_run:
            push_file_adb(adb_bin, target, tmp_pl, playlists_dir, dry_run=False)

    # Hiển thị danh sách file trên box
    if not args.dry_run:
        ls_proc = run_adb(
            adb_bin,
            ["-s", target, "shell", f"ls -lh '{ps1_dir}' '{psp_dir}'"],
            check=False,
        )
        if ls_proc.stdout.strip():
            print("\n[TRÊN ANDROID BOX HIỆN CÓ]:")
            print(ls_proc.stdout.strip())
    else:
        print("\n[DRY-RUN] Kiểm tra xong. Không có file nào bị tải hoặc đẩy thật.")

    print("\nHOÀN TẤT!")
    print("  • Chơi PS1: mở RetroArch -> playlist 'Football - Android Box' (SwanStation / PCSX ReARMed).")
    print("  • Chơi PSP: mở PPSSPP -> Browse -> ROMs -> PSP.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
