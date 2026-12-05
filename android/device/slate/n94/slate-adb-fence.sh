#!/system/bin/sh
#
# adbd on this build listens on TCP 5555 on every address and asks nobody
# who they are (userdebug: ro.adb.secure is 0), and `adb root` is a root
# shell.  On the cable to the development computer that is the point.  On
# Wi-Fi it would be a root shell for the whole network.
#
# So: adb is answered only on the loopback and on the interfaces the outer
# Linux keeps for the development link (usb0 on the iPad; eth0 / lan0 are
# the emulator's wired link).  Everything else -- wlan0 -- is dropped.
#
# Run by init when boot completes (init.n94.rc).  netd empties filter/INPUT
# when it starts, so this has to come after it; if netd is ever restarted
# the rule is gone until the next boot.
for t in iptables ip6tables; do
    $t -w -N slate_adb 2>/dev/null || $t -w -F slate_adb
    for i in lo usb0 eth0 lan0; do
        $t -w -A slate_adb -i $i -j RETURN
    done
    $t -w -A slate_adb -j DROP
    $t -w -C INPUT -p tcp --dport 5555 -j slate_adb 2>/dev/null ||
        $t -w -I INPUT 1 -p tcp --dport 5555 -j slate_adb
done
