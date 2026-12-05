#!/usr/bin/env bash
# boot-4s-android.sh -- boot Slate OS's Android edition on the iPhone 4S, over the cable.
#
#   1. phone in iOS 6.1.3, home screen, plugged in, on Wi-Fi (ssh host "iphone4s"),
#      iOS up for a minute or two
#   2. ~/Projects/iphone4s/boot-4s-android.sh
#   3. when the screen goes DARK: wait 3-5 s, then press Home once
#
# Android's files come from the store on this PC (~/slate-build/store, served by
# store.sh up once the cable link is there).  First boot of a new image takes a
# few minutes (dexopt).  Linux `reboot` hangs on the 4S: Power+Home to get out.
set -u
P=~/Projects/iphone4s; SL=$P/SlateOS; L=$P/build/boot-4s-android.log
export SLATE_DEVICE=n94 AOSP=$HOME/slate-build/aosp STORE=$HOME/slate-build/store
say() { printf '\e[1m==> %s\e[0m\n' "$*" | tee -a "$L"; }
: > "$L"
mountpoint -q ~/slate-build || { say "~/slate-build is not mounted -- see NOTES.md (loop-mount /mnt/storage2/slate-aosp.ext4)"; exit 1; }
[ -s $STORE/system.sfs ] || { say "no store at $STORE"; exit 1; }
# data.img is Android's /data over the cable: mounted on this PC at the same time = a corrupt ext4
for dev in $(losetup -j "$STORE/data.img" | cut -d: -f1); do
    mnt=$(findmnt -n -o TARGET -S "$dev" | tr '\n' ' ')
    say "data.img is mounted on this PC: ${mnt:-$dev} -- Android can't use it at the same time"
    ans=n
    [ -t 0 ] && read -r -p "    unmount it now? [y/N] " ans
    case "$ans" in
        y|Y|yes|YES) sync
            for m in $mnt; do sudo umount "$m" || { say "could not unmount $m (a terminal or file manager still in it?)"; exit 1; }; done
            sudo losetup -d "$dev" 2>/dev/null
            say "unmounted ${mnt:-$dev}" ;;
        *) say "left mounted: unmount it, then run this again"; exit 1 ;;
    esac
done
say "checking iOS"
ssh -o ConnectTimeout=8 iphone4s true || { say "no ssh to iOS (iphone4s)"; exit 1; }
say "starting kloader: SCREEN GOES DARK -> wait 3-5 s -> press Home once"
timeout 20 ssh iphone4s 'cd /var/root/kdfu && rm -f kl.log && sh -c "trap \"\" HUP PIPE TERM; exec ./kloader ./ibss > /var/root/kdfu/kl.log 2>&1" </dev/null >/dev/null 2>&1 & sleep 2' >>"$L" 2>&1
timeout 600 bash -c 'until lsusb | grep -q "05ac:1227"; do sleep 1; done' || { say "no DFU after 10 min: Power+Home back to iOS, try again"; exit 1; }
say "DFU -- sending iBEC and the Android-edition kernel"
cd "$SL" && ./cascadia n94 flash --skip-pwn \
    --ibec "$SL/devices/a5/build/n94/firmware/iBEC.patched.autogo.plain.dfu" >>"$L" 2>&1 || { say "flash failed (log $L)"; exit 1; }
say "link is up -- starting the store server"
android/scripts/store.sh up >>"$L" 2>&1 || say "store.sh up failed (log $L)"
# The phone's kernel log, live, to build/netconsole-4s.log: a crash that resets the phone
# into iOS (which wipes Linux's log) still leaves its last lines here.
pkill -f 'socat -u UDP-RECV:6666' 2>/dev/null
setsid socat -u UDP-RECV:6666,bind=10.55.0.1 OPEN:$P/build/netconsole-4s.log,creat,append </dev/null >/dev/null 2>&1 &
ssh -o ConnectTimeout=8 root@10.55.0.2 'd=/sys/kernel/config/netconsole; mountpoint -q /sys/kernel/config || mount -t configfs none /sys/kernel/config
    mkdir -p $d/pc && cd $d/pc && echo usb0 > dev_name && echo 10.55.0.2 > local_ip && echo 10.55.0.1 > remote_ip &&
    echo 02:94:00:00:00:01 > remote_mac && echo 6666 > remote_port && echo 1 > enabled && dmesg -n 8 && echo netconsole on' >>"$L" 2>&1 \
    && say "kernel log streaming to build/netconsole-4s.log" || say "netconsole setup failed (log $L)"
say "Android starts by itself once it sees the store (log on the phone: /tmp/slate-android.log)"
cat <<'EOF'
Watch:   ssh root@10.55.0.2 'tail -f /tmp/slate-android.log'
Status:  ssh root@10.55.0.2 'slate-android status'
adb:     adb connect 10.55.0.2:5555
Touch (if Android doesn't start it): ssh root@10.55.0.2 'cat /tmp/z2boot.log | tail -3'
EOF
