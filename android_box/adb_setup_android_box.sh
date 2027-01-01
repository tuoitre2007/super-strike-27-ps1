#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

BOX_IP=""
INSTALL_APKS=0
USE_1080P_VULKAN=0
APPLY_TWEAKS=0
SKIP_GAMES=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --ip) BOX_IP="${2:-}"; shift 2 ;;
    --install-apks) INSTALL_APKS=1; shift ;;
    --1080p-vulkan) USE_1080P_VULKAN=1; shift ;;
    --apply-tweaks) APPLY_TWEAKS=1; shift ;;
    --skip-games) SKIP_GAMES=1; shift ;;
    -h|--help)
      echo "Cach dung: $0 --ip <IP[:5555]> [--install-apks] [--1080p-vulkan] [--apply-tweaks] [--skip-games]"
      exit 0
      ;;
    *) echo "[LOI] Tham so khong hop le: $1" >&2; exit 1 ;;
  esac
done

if ! command -v adb >/dev/null 2>&1; then
  echo "[LOI] Khong tim thay 'adb'. Cai android-tools / platform-tools truoc." >&2
  exit 1
fi

if [[ -z "$BOX_IP" ]]; then
  read -r -p "Nhap IP Android Box (vi du 192.168.1.50): " BOX_IP
fi
[[ "$BOX_IP" == *:* ]] || BOX_IP="${BOX_IP}:5555"

echo "===================================================================="
echo "  TOI UU & CAI DAT DU AN BONG DA CHO ANDROID BOX (Android 10 arm64)"
echo "===================================================================="

connected=0
for i in 1 2 3; do
  echo "[1/6] Ket noi ADB toi $BOX_IP (lan $i/3)..."
  adb connect "$BOX_IP" || true
  if adb -s "$BOX_IP" get-state 2>/dev/null | grep -q "device"; then
    connected=1
    break
  fi
  sleep 2
done
if [[ "$connected" -ne 1 ]]; then
  echo "[LOI] Khong ket noi duoc toi $BOX_IP." >&2
  exit 1
fi

echo "[2/6] Kiem tra cau hinh box..."
adb -s "$BOX_IP" shell 'echo "Model: $(getprop ro.product.model) | Platform: $(getprop ro.board.platform) | Android $(getprop ro.build.version.release) ($(getprop ro.product.cpu.abi))"; pm list features | grep vulkan || echo "Vulkan: khong thay feature"; free -m | head -n 2; df -h /data | tail -n 1'

if [[ "$INSTALL_APKS" -eq 1 ]]; then
  echo "[3/6] Tai APK chinh thuc tu PC va cai qua adb install -r..."
  APK_DIR="$SCRIPT_DIR/downloaded_apks"
  mkdir -p "$APK_DIR"
  for entry in \
    "RetroArch_aarch64|https://buildbot.libretro.com/stable/1.20.0/android/RetroArch_aarch64.apk" \
    "PPSSPP|https://www.ppsspp.org/files/1_20_4/ppsspp.apk" \
    "SmartTube|https://github.com/yuliskov/SmartTube/releases/download/33.07s/SmartTube_stable_33.07_arm64-v8a.apk" \
    "LauncherTV|https://github.com/alescdb/LauncherTV/releases/download/v2.0.2/LauncherTV-2.0.2.apk"
  do
    name="${entry%%|*}"
    url="${entry#*|}"
    dst="$APK_DIR/${name}.apk"
    echo "      -> Dang tai $name..."
    curl -fL -o "$dst" "$url"
    if [[ "$name" == "LauncherTV" ]]; then
      sha_expected="$(curl -fsL "${url}.sha256" | awk '{print tolower($1)}')"
      sha_actual="$(sha256sum "$dst" | awk '{print tolower($1)}')"
      if [[ "$sha_expected" != "$sha_actual" ]]; then
        echo "[LOI] SHA-256 khong khop cho LauncherTV!" >&2
        exit 1
      fi
      echo "         SHA-256 OK"
    fi
    echo "      -> Dang cai $name..."
    adb -s "$BOX_IP" install -r "$dst"
  done
else
  echo "[3/6] Bo qua tai/cai APK (them --install-apks neu muon)."
fi

echo "[4/6] Tao thu muc ROMs va RetroArch tren /sdcard/..."
adb -s "$BOX_IP" shell 'mkdir -p /sdcard/ROMs/PS1 /sdcard/ROMs/PSP /sdcard/RetroArch/system /sdcard/RetroArch/playlists /sdcard/RetroArch/config/SwanStation /sdcard/RetroArch/config/PCSX-ReARMed'

echo "[5/6] Day cau hinh RetroArch (.opt) va playlist..."
if [[ "$USE_1080P_VULKAN" -eq 1 ]]; then
  SWAN_SRC="$SCRIPT_DIR/retroarch/config/SwanStation/SwanStation_1080p_Vulkan.opt"
else
  SWAN_SRC="$SCRIPT_DIR/retroarch/config/SwanStation/SwanStation.opt"
fi
adb -s "$BOX_IP" push "$SWAN_SRC" /sdcard/RetroArch/config/SwanStation/SwanStation.opt
adb -s "$BOX_IP" push "$SCRIPT_DIR/retroarch/config/PCSX-ReARMed/PCSX-ReARMed.opt" /sdcard/RetroArch/config/PCSX-ReARMed/PCSX-ReARMed.opt

if [[ "$SKIP_GAMES" -eq 0 ]]; then
  for ss_cand in "$SCRIPT_DIR/games/SuperStrike27.chd" "$ROOT_DIR/dist/SuperStrike27.chd"; do
    if [[ -f "$ss_cand" ]]; then
      echo "      -> Day SuperStrike27.chd..."
      adb -s "$BOX_IP" push "$ss_cand" /sdcard/ROMs/PS1/SuperStrike27.chd
      break
    fi
  done

  WE_OUT="$ROOT_DIR/we2002_mod_kit/output"
  if [[ -f "$WE_OUT/WE2002_M15_Mod.chd" ]]; then
    echo "      -> Day WE2002_M15_Mod.chd..."
    adb -s "$BOX_IP" push "$WE_OUT/WE2002_M15_Mod.chd" /sdcard/ROMs/PS1/WE2002_M15_Mod.chd
  elif [[ -f "$WE_OUT/WE2002_M15_Mod.bin" && -f "$WE_OUT/WE2002_M15_Mod.cue" ]]; then
    echo "      -> Day WE2002_M15_Mod.bin + .cue..."
    adb -s "$BOX_IP" push "$WE_OUT/WE2002_M15_Mod.bin" /sdcard/ROMs/PS1/WE2002_M15_Mod.bin
    adb -s "$BOX_IP" push "$WE_OUT/WE2002_M15_Mod.cue" /sdcard/ROMs/PS1/WE2002_M15_Mod.cue
  fi

  if [[ -f "$WE_OUT/Football - Android Box.lpl" ]]; then
    adb -s "$BOX_IP" push "$WE_OUT/Football - Android Box.lpl" "/sdcard/RetroArch/playlists/Football - Android Box.lpl"
  elif [[ -f "$SCRIPT_DIR/playlists/Football - Android Box.lpl" ]]; then
    adb -s "$BOX_IP" push "$SCRIPT_DIR/playlists/Football - Android Box.lpl" "/sdcard/RetroArch/playlists/Football - Android Box.lpl"
  fi
fi

if [[ "$APPLY_TWEAKS" -eq 1 ]]; then
  echo "[6/6] Ap dung tinh chinh an toan Android 10..."
  adb -s "$BOX_IP" shell 'settings put global window_animation_scale 0; settings put global transition_animation_scale 0; settings put global animator_duration_scale 0; settings put global stay_on_while_plugged_in 3; settings put system screen_off_timeout 1800000'
else
  echo "[6/6] Bo qua tinh chinh he thong (them --apply-tweaks neu muon)."
fi

echo "HOAN TAT!"
