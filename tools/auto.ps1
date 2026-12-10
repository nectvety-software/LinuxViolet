# NovaLinux automation pipeline: build, test, and optionally flash the phone
# through recovery. Pure Linux toolchain (no Android, no APK).
#
#   tools\auto.ps1                  host preview + aarch64 build + unit tests
#   tools\auto.ps1 -Profile        also dump the connected device's profile
#   tools\auto.ps1 -Flash          rebuild rootfs/boot image and flash via recovery
#
# The phone is controlled over the USB link (SSH, 192.168.42.1).
param(
    [switch]$Profile,
    [switch]$Flash
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Py = 'D:\Program\Python\python.exe'
$Repo = '/mnt/d/os-system/LinuxViolet'

function Step($msg) { Write-Host "==> $msg" -ForegroundColor Cyan }
function InvokeWsl($cmd, $fail = $true) {
    wsl.exe -e bash -lc $cmd
    if ($fail -and $LASTEXITCODE -ne 0) { throw "wsl step failed: $cmd" }
}
function Phone($cmd, $fail = $true) {
    $out = & $Py "$Root\tools\ssh-exec.py" run $cmd 2>&1
    if ($LASTEXITCODE -ne 0 -and $fail) { throw "phone step failed: $cmd`n$out" }
    return $out
}
function PhoneUp() {
    try { $null = Phone 'hostname' $true; return $true } catch { return $false }
}
function WaitPhone($name, $tries = 15) {
    for ($i = 0; $i -lt $tries; $i++) {
        if (PhoneUp) {
            $h = Phone 'hostname' $false
            if ($h -match $name) { return }
        }
        Start-Sleep -Seconds 6
    }
    throw "phone did not come back as $name"
}

Step 'host preview + aarch64 build'
InvokeWsl "cd $Repo && bash tools/build-ui.sh"

Step 'unit tests (MTP responder protocol)'
InvokeWsl "cd $Repo/tools/mtp && gcc -O1 -o mtp-responder-host mtp-responder.c && timeout 60 python3 test_mtp.py >/dev/null && echo MTP-TESTS-OK"

Step 'browser engine test'
InvokeWsl "cd $Repo/tools/browser && gcc -std=gnu11 -I. test_wml.c wml.c -o /mnt/d/os-system/LinuxViolet/out/test_wml && printf '<html><title>T</title><body><h1>Hello</h1><p>World</p></body></html>' > /mnt/d/os-system/LinuxViolet/out/t.html && /mnt/d/os-system/LinuxViolet/out/test_wml /mnt/d/os-system/LinuxViolet/out/t.html | head -1 | grep -q 'lines=[1-9]' && echo BROWSER-ENGINE-OK"

if ($Profile) {
    Step 'device profile'
    $prof = @()
    $prof += Phone 'uname -a'
    $prof += Phone 'gptnames | head -40'
    $prof += Phone 'gunzip -c /proc/config.gz | grep -e CONFIG_BT -e CONFIG_USB_CONFIGFS -e CONFIG_DRM -e CONFIG_SND -e CONFIG_WLAN | head -60'
    $prof += Phone 'ls /sys/class/net /sys/class/bluetooth /sys/class/backlight 2>/dev/null'
    New-Item -ItemType Directory -Force "$Root\out" | Out-Null
    $prof | Set-Content "$Root\out\device-profile.txt"
    Write-Host "profile -> out\device-profile.txt"
}

if ($Flash) {
    Step 'check device'
    if (-not (PhoneUp)) { throw 'phone not reachable over USB' }

    Step 'build rootfs + boot image'
    InvokeWsl "cd $Repo && bash build/make_rootfs.sh > /tmp/mkrootfs.log 2>&1 && bash build/build_boot.sh > /tmp/mkboot.log 2>&1"
    InvokeWsl "cd $Repo/out && cp -f boot-novalinux.img boot-novalinux.prev.img && cp -f /root/build/out/boot-novalinux.img boot-novalinux.img"
    $sha = (InvokeWsl "sha256sum $Repo/out/boot-novalinux.img" $false).Split(' ')[0]
    Write-Host "boot image sha256: $sha"

    Step 'ask the bootloader for recovery (misc boot-recovery)'
    $null = Phone 'dd if=/dev/mmcblk0p50 of=/opt/misc_bcb.bak bs=1024 count=2 2>/dev/null; echo backed-up'
    $bcb = New-Object byte[] 2048
    [Text.Encoding]::ASCII.GetBytes('boot-recovery').CopyTo($bcb, 0)
    $tmp = Join-Path $env:TEMP 'bcb.bin'
    [IO.File]::WriteAllBytes($tmp, $bcb)
    $null = & $Py "$Root\tools\ssh-exec.py" put $tmp /tmp/bcb.bin
    $null = Phone 'dd if=/tmp/bcb.bin of=/dev/mmcblk0p50 bs=1024 count=2 conv=fsync 2>/dev/null; sync; echo bcb-written'
    try { $null = Phone 'sync; reboot -f' $false } catch { }
    WaitPhone 'violet-recovery'

    Step 'serve out/ and flash'
    $srv = Start-Process $Py -ArgumentList '-m', 'http.server', '8000', '--directory', "$Root\out" -PassThru -WindowStyle Hidden
    try {
        Start-Sleep -Seconds 1
        $r = Phone "flash-novalinux $sha -y"
        $r
        if (-not ($r -match 'VERIFIED')) { throw 'flash not verified' }
    } finally {
        Stop-Process -Id $srv.Id -ErrorAction SilentlyContinue
    }

    Step 'restore misc and reboot'
    $null = Phone 'dd if=/dev/zero of=/dev/mmcblk0p50 bs=1024 count=2 conv=fsync 2>/dev/null; sync; echo misc-zeroed'
    try { $null = Phone 'sync; reboot -f' $false } catch { }
    WaitPhone 'violet-linux'

    Step 'verify the launcher hash'
    $dev = (Phone 'sha256sum /usr/bin/nova-launcher').Split(' ')[0]
    $loc = (InvokeWsl "sha256sum /root/build/rootfs/usr/bin/nova-launcher" $false).Split(' ')[0]
    if ($dev -ne $loc) { throw "launcher hash mismatch: $dev != $loc" }
    Write-Host "launcher verified: $dev"
}

Step 'done'
exit 0
