#!/usr/bin/env bash
#
# Slate OS's store on this computer: the files the iPad's
# Android runs from, and the NFS server that hands them out.
#
#   android/scripts/store.sh images     system.sfs and ramdisk.img from the last AOSP build
#   android/scripts/store.sh data [GB]  a new, empty data.img (refuses to replace one)
#   android/scripts/store.sh up         start the server (docker, restarts by itself): NFS for
#                                       the files, network block devices for the two images
#   android/scripts/store.sh down       stop and remove it
#   android/scripts/store.sh status
#
# STORE= is the directory (default /mnt/development/SlateAndroid/store).  The
# server listens on the cable's address only (BIND=10.55.0.1, ports 12049 and 12050) and
# exports to the iPad's (CLIENTS=10.55.0.2); for the store over Wi-Fi, give
# both the computer's LAN address and the iPad's.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AOSP="${AOSP:-/mnt/development/SlateAndroid/aosp}"
STORE="${STORE:-/mnt/development/SlateAndroid/store}"
OUT="$AOSP/out/target/product/${SLATE_DEVICE:-k93}"
BUILD_IMAGE="${BUILD_IMAGE:-slate-android-build:latest}"
NAME="${NAME:-slate-store}"
BIND="${BIND:-10.55.0.1}"; PORT="${PORT:-12049}"; NBD_PORT="${NBD_PORT:-12050}"; CLIENTS="${CLIENTS:-10.55.0.2}"

say()  { printf '==> %s\n' "$*"; }
fail() { printf 'error: %s\n' "$*" >&2; exit 1; }
dock() {
    if docker info >/dev/null 2>&1; then docker "$@"
    else sg docker -c "docker $(printf '%q ' "$@")"; fi
}

cmd_images() {
    [ -s "$OUT/system.img" ] && [ -s "$OUT/ramdisk.img" ] || fail "no system.img / ramdisk.img in $OUT -- android/scripts/build.sh build"
    mkdir -p "$STORE"
    # Android's build writes a SquashFS system image sparse unless told not
    # to; the iPad loop-mounts the file, so it has to be the plain one.
    if [ "$(head -c 4 "$OUT/system.img" | od -An -tx1 | tr -d ' ')" = "3aff26ed" ]; then
        say "system.img is sparse: unpacking"
        dock run --rm --user "$(id -u):$(id -g)" -v "$OUT":/out -v "$STORE":/store "$BUILD_IMAGE" \
            simg2img /out/system.img /store/system.sfs.new
    else
        cp "$OUT/system.img" "$STORE/system.sfs.new"
    fi
    [ "$(head -c 4 "$STORE/system.sfs.new")" = "hsqs" ] || fail "system.img is not SquashFS"
    mv "$STORE/system.sfs.new" "$STORE/system.sfs"
    cp "$OUT/ramdisk.img" "$STORE/ramdisk.img"
    ( cd "$STORE" && sha256sum system.sfs ramdisk.img > images.sha256 )
    ls -la "$STORE"
}

cmd_data() {
    local gb="${1:-2}"
    mkdir -p "$STORE"
    [ ! -e "$STORE/data.img" ] || fail "$STORE/data.img exists: it is the tablet's data.  Move it away yourself to start again."
    truncate -s "${gb}G" "$STORE/data.img"
    # in the container: its mke2fs is the version Android 8.1's e2fsck knows
    dock run --rm --user "$(id -u):$(id -g)" -v "$STORE":/store "$BUILD_IMAGE" \
        mke2fs -q -t ext4 -F -L userdata -m 0 -E lazy_itable_init=1 /store/data.img
    say "data.img: ${gb} GB, sparse"
}

cmd_up() {
    [ -d "$STORE" ] || fail "no store at $STORE"
    dock build -q -t slate-store:latest "$HERE/store-server" >/dev/null
    dock rm -f "$NAME" >/dev/null 2>&1 || true
    dock run -d --name "$NAME" --init --restart unless-stopped --network host \
        -e BIND="$BIND" -e PORT="$PORT" -e NBD_PORT="$NBD_PORT" -e CLIENTS="$CLIENTS" \
        -v "$STORE":/store slate-store:latest >/dev/null
    sleep 1
    dock logs "$NAME" 2>&1 | tail -4
}

case "${1:-}" in
    images) cmd_images ;;
    data)   shift; cmd_data "$@" ;;
    up)     cmd_up ;;
    down)   dock rm -f "$NAME" ;;
    status) dock ps -a --filter "name=$NAME" --format '{{.Names}}: {{.Status}}'; ls -la "$STORE" 2>/dev/null ;;
    *) sed -n '2,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
