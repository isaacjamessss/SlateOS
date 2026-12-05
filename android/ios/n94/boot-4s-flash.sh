#!/usr/bin/env bash
# boot-4s-flash.sh -- iPhone 4S: iOS -> Slate OS Android, running from the phone's OWN FLASH.
#
#   1. phone on the iOS home screen, on Wi-Fi (ssh host "iphone4s"), USB cable plugged in
#   2. ~/Projects/iphone4s/boot-4s-flash.sh
#   3. when the screen goes DARK: wait 3-5 s, then press Home once
#
# The PC only sends the kernel (USB, DFU).  Android's system and /data come from the
# 8 GiB "Linux" partition on the flash (no store server is started), so once Android
# is up the cable can come out.  Off: hold Power+Home (Linux reboot hangs on the 4S).
set -u
P=~/Projects/iphone4s; SL=$P/SlateOS; L=$P/build/boot-4s-flash.log
say() { printf '\e[1m==> %s\e[0m\n' "$*" | tee -a "$L"; }
: > "$L"
docker stop slate-store >/dev/null 2>&1      # no PC store: Android takes the flash
say "checking iOS"
ssh -o ConnectTimeout=8 iphone4s true || { say "no ssh to iOS (host iphone4s)"; exit 1; }
say "iOS: unmounting the Slate volume and starting kloader -- SCREEN DARK -> wait 3-5 s -> press Home"
timeout 20 ssh iphone4s 'slate' >>"$L" 2>&1
timeout 600 bash -c 'until lsusb | grep -q "05ac:1227"; do sleep 1; done' || { say "no DFU after 10 min: Power+Home back to iOS, try again"; exit 1; }
say "DFU -- sending iBEC and the kernel"
cd "$SL" && ./cascadia n94 flash --skip-pwn \
    --ibec "$SL/devices/a5/build/n94/firmware/iBEC.patched.autogo.plain.dfu" >>"$L" 2>&1 || { say "flash failed (log $L)"; exit 1; }
say "Linux is up; Android starts from the flash by itself (about a minute after a 20 s wait for a PC store)"
say "adb: adb connect 10.55.0.2:5555   |   log: ssh root@10.55.0.2 tail -f /tmp/slate-android.log"
