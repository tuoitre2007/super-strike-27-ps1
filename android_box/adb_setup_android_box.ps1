param(
    [Parameter(Mandatory = $false)]
    [string]$BoxIp = "",
    [switch]$InstallApks,
    [switch]$Use1080pVulkan,
    [switch]$ApplyTweaks,
    [switch]$SkipGames
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir

if (-not (Get-Command adb -ErrorAction SilentlyContinue)) {
    Write-Host "[LOI] Khong tim thay lenh 'adb' trong PATH." -ForegroundColor Red
    Write-Host "      Tai Android SDK Platform Tools tai: https://developer.android.com/tools/releases/platform-tools"
    Write-Host "      Giai nen va them thu muc platform-tools vao PATH (hoac dat adb.exe cung thu muc nay)."
    exit 1
}

if ([string]::IsNullOrWhiteSpace($BoxIp)) {
    $BoxIp = (Read-Host "Nhap IP Android Box (vi du 192.168.1.50 hoac 192.168.1.50:5555)").Trim()
}
if ([string]::IsNullOrWhiteSpace($BoxIp)) {
    Write-Host "[LOI] Chua nhap IP Android Box." -ForegroundColor Red
    exit 1
}
if ($BoxIp -notmatch ":") {
    $BoxIp = "${BoxIp}:5555"
}

Write-Host "====================================================================" -ForegroundColor Cyan
Write-Host "  TOI UU & CAI DAT DU AN BONG DA CHO ANDROID BOX (Android 10 arm64)" -ForegroundColor Cyan
Write-Host "====================================================================" -ForegroundColor Cyan

# 1. Ket noi ADB co retry (khac phuc loi 'connect() must be called first')
$connected = $false
for ($i = 1; $i -le 3; $i++) {
    Write-Host "[1/6] Ket noi ADB toi $BoxIp (lan $i/3)..."
    $out = & adb connect $BoxIp 2>&1 | Out-String
    Write-Host "      $($out.Trim())"
    $state = & adb -s $BoxIp get-state 2>$null
    if ($state -match "device") {
        $connected = $true
        break
    }
    Start-Sleep -Seconds 2
}
if (-not $connected) {
    Write-Host "[LOI] Khong ket noi duoc toi $BoxIp. Hay bat USB/Network Debugging va chap nhan popup tren TV." -ForegroundColor Red
    exit 1
}

function Invoke-BoxShell {
    param([string]$Cmd)
    & adb -s $BoxIp shell $Cmd
}

# 2. Kiem tra cau hinh phan cung & Vulkan
Write-Host "[2/6] Kiem tra cau hinh box..."
$model = (Invoke-BoxShell "getprop ro.product.model") -join ""
$soc = (Invoke-BoxShell "getprop ro.board.platform") -join ""
$abi = (Invoke-BoxShell "getprop ro.product.cpu.abi") -join ""
$ver = (Invoke-BoxShell "getprop ro.build.version.release") -join ""
$vulkan = (Invoke-BoxShell "pm list features | grep vulkan") -join "; "
Write-Host "      Model   : $model | Platform: $soc | Android $ver ($abi)"
Write-Host "      Vulkan  : $(if ($vulkan) { $vulkan } else { 'KHONG THAY FEATURE VULKAN (nen dung OpenGL/Auto)' })"
Invoke-BoxShell "free -m | head -n 2; df -h /data | tail -n 1"

# 3. (Tuy chon) Tai & cai APK chinh thuc tu PC (khac phuc loi THIEU_CURL_WGET tren box)
if ($InstallApks) {
    Write-Host "[3/6] Tai APK chinh thuc tren PC va cai qua adb install -r..."
    $ApkDir = Join-Path $ScriptDir "downloaded_apks"
    New-Item -ItemType Directory -Force -Path $ApkDir | Out-Null

    $Apps = @(
        @{ Name = "RetroArch_aarch64"; Url = "https://buildbot.libretro.com/stable/1.20.0/android/RetroArch_aarch64.apk"; Sha256 = "" },
        @{ Name = "PPSSPP";            Url = "https://www.ppsspp.org/files/1_20_4/ppsspp.apk"; Sha256 = "" },
        @{ Name = "SmartTube";         Url = "https://github.com/yuliskov/SmartTube/releases/download/33.07s/SmartTube_stable_33.07_arm64-v8a.apk"; Sha256 = "" },
        @{ Name = "LauncherTV";        Url = "https://github.com/alescdb/LauncherTV/releases/download/v2.0.2/LauncherTV-2.0.2.apk"; Sha256Url = "https://github.com/alescdb/LauncherTV/releases/download/v2.0.2/LauncherTV-2.0.2.apk.sha256" }
    )
    foreach ($app in $Apps) {
        $dst = Join-Path $ApkDir "$($app.Name).apk"
        Write-Host "      -> Dang tai $($app.Name)..."
        Invoke-WebRequest -Uri $app.Url -OutFile $dst -UseBasicParsing
        if ($app.Sha256Url) {
            $expected = ((Invoke-WebRequest -Uri $app.Sha256Url -UseBasicParsing).Content.Trim().Split(" ")[0]).ToLower()
            $actual = (Get-FileHash -Path $dst -Algorithm SHA256).Hash.ToLower()
            if ($actual -ne $expected) {
                throw "SHA-256 khong khop cho $($app.Name): expected=$expected actual=$actual"
            }
            Write-Host "         SHA-256 OK"
        }
        Write-Host "      -> Dang cai $($app.Name)..."
        & adb -s $BoxIp install -r $dst
    }
} else {
    Write-Host "[3/6] Bo qua tai/cai APK (them co -InstallApks neu muon tai va cai tu dong tu PC)."
}

# 4. Tao cay thu muc sach tren bo nho trong
Write-Host "[4/6] Tao thu muc ROMs va RetroArch tren /sdcard/..."
Invoke-BoxShell "mkdir -p /sdcard/ROMs/PS1 /sdcard/ROMs/PSP /sdcard/RetroArch/system /sdcard/RetroArch/playlists /sdcard/RetroArch/config/SwanStation /sdcard/RetroArch/config/PCSX-ReARMed"

# 5. Day cau hinh toi uu + playlist + game
Write-Host "[5/6] Day cau hinh RetroArch (.opt) va playlist..."
$swanSrc = if ($Use1080pVulkan) {
    Join-Path $ScriptDir "retroarch\config\SwanStation\SwanStation_1080p_Vulkan.opt"
} else {
    Join-Path $ScriptDir "retroarch\config\SwanStation\SwanStation.opt"
}
& adb -s $BoxIp push $swanSrc "/sdcard/RetroArch/config/SwanStation/SwanStation.opt"
& adb -s $BoxIp push (Join-Path $ScriptDir "retroarch\config\PCSX-ReARMed\PCSX-ReARMed.opt") "/sdcard/RetroArch/config/PCSX-ReARMed/PCSX-ReARMed.opt"

if (-not $SkipGames) {
    $candidates = @(
        (Join-Path $ScriptDir "games\SuperStrike27.chd"),
        (Join-Path $RootDir "dist\SuperStrike27.chd")
    )
    $ssChd = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($ssChd) {
        Write-Host "      -> Day SuperStrike27.chd..."
        & adb -s $BoxIp push $ssChd "/sdcard/ROMs/PS1/SuperStrike27.chd"
    }

    $weOut = Join-Path $RootDir "we2002_mod_kit\output"
    $weChd = Join-Path $weOut "WE2002_M15_Mod.chd"
    $weBin = Join-Path $weOut "WE2002_M15_Mod.bin"
    $weCue = Join-Path $weOut "WE2002_M15_Mod.cue"
    if (Test-Path $weChd) {
        Write-Host "      -> Day WE2002_M15_Mod.chd..."
        & adb -s $BoxIp push $weChd "/sdcard/ROMs/PS1/WE2002_M15_Mod.chd"
    } elseif ((Test-Path $weBin) -and (Test-Path $weCue)) {
        Write-Host "      -> Day WE2002_M15_Mod.bin + .cue..."
        & adb -s $BoxIp push $weBin "/sdcard/ROMs/PS1/WE2002_M15_Mod.bin"
        & adb -s $BoxIp push $weCue "/sdcard/ROMs/PS1/WE2002_M15_Mod.cue"
    } else {
        Write-Host "      (Chua thay WE2002_M15_Mod.chd/.bin - chi day SuperStrike27.chd)"
    }

    $wePlaylist = Join-Path $weOut "Football - Android Box.lpl"
    $defaultPlaylist = Join-Path $ScriptDir "playlists\Football - Android Box.lpl"
    if (Test-Path $wePlaylist) {
        & adb -s $BoxIp push $wePlaylist "/sdcard/RetroArch/playlists/Football - Android Box.lpl"
    } elseif (Test-Path $defaultPlaylist) {
        & adb -s $BoxIp push $defaultPlaylist "/sdcard/RetroArch/playlists/Football - Android Box.lpl"
    }
}

# 6. Tinh chinh an toan cho Android 10 gaming
if ($ApplyTweaks) {
    Write-Host "[6/6] Ap dung tinh chinh an toan Android 10 (tat animation, khong ngu man hinh khi cam sac)..."
    Invoke-BoxShell "settings put global window_animation_scale 0; settings put global transition_animation_scale 0; settings put global animator_duration_scale 0; settings put global stay_on_while_plugged_in 3; settings put system screen_off_timeout 1800000"
} else {
    Write-Host "[6/6] Bo qua tinh chinh he thong (them co -ApplyTweaks neu muon ap dung)."
}

Write-Host ""
Write-Host "HOAN TAT! Mo RetroArch -> Online Updater -> Core Downloader -> tai 'Sony - PlayStation (SwanStation)'" -ForegroundColor Green
Write-Host "Neu giat/man hinh den: tai them 'Sony - PlayStation (PCSX ReARMed)' roi mo playlist 'Football - Android Box'." -ForegroundColor Green
