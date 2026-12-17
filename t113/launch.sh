#!/bin/sh
set -eu
# Preserve a ROM path supplied relative to the caller's working directory.
if [ "$#" -gt 0 ]; then
    case "$1" in
        /*|-*) ;;
        *) rom="$PWD/$1"; shift; set -- "$rom" "$@" ;;
    esac
fi
cd "$(dirname "$0")"
export HOME="$PWD" SDL_VIDEODRIVER=NDS
# T113Boy event numbers can change after reconnects. Explicit paths win.
for path in /sys/class/input/event*; do
    [ -r "$path/device/name" ] || continue
    case "$(cat "$path/device/name")" in
        touch_sub_dev) export NDS_TOUCH="${NDS_TOUCH-/dev/input/${path##*/}}" ;;
        *PMHID*|*pmhid*|*Keyboard*) export NDS_INPUT="${NDS_INPUT:-/dev/input/${path##*/}}" ;;
    esac
done
export NDS_FB="${NDS_FB:-/dev/fb0}" NDS_INPUT="${NDS_INPUT:-/dev/input/event0}"
export NDS_SCALE="${NDS_SCALE:-fit}" NDS_DEBUG_LEVEL="${NDS_DEBUG_LEVEL:-ERROR}"
# On T113Boy, closing a failed framebuffer export can break later mappings.
export NDS_G2D="${NDS_G2D:-0}"
export LD_LIBRARY_PATH="$PWD/hack/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
[ -x /lib/ld-linux-armhf.so.3 ] || { echo "ARM hard-float glibc loader missing" >&2; exit 1; }
if [ "${1:-}" = --panel-test ]; then
    exec ./panel-test
fi
if [ "${1:-}" = --check ]; then
    /lib/ld-linux-armhf.so.3 --list ./drastic
    echo "Display $NDS_FB, scale $NDS_SCALE, controls $NDS_INPUT"
    echo "G2D requested: $NDS_G2D. Use --panel-test to verify the active scaler."
    if [ -n "${NDS_TOUCH:-}" ]; then
        [ -r "$NDS_TOUCH" ] || { echo "Cannot read $NDS_TOUCH" >&2; exit 1; }
    fi
    [ -r "$NDS_FB" ] && [ -w "$NDS_FB" ] && [ -r "$NDS_INPUT" ] || exit 1
    exit 0
fi
mkdir -p backup savestates
if [ "${#PWD}" -gt 200 ]; then
    echo "Use a shorter install path for DraStic's fixed-size paths" >&2
    exit 1
fi
# Use the native codec only on T113Boy. Preserve external ALSA profiles.
if [ "${NDS_AUDIO:-auto}" != system ] && [ -z "${ALSA_CONFIG_PATH:-}" ] &&
   [ -r "$PWD/t113boy-alsa.conf" ] && [ -d /proc/asound/audiocodec ] &&
   grep -qs 'Soft Volume Master' /etc/asound.conf; then
    export ALSA_CONFIG_PATH="$PWD/t113boy-alsa.conf"
fi
LD_PRELOAD="$PWD/hack/lib/libdtr.so" exec ./drastic "$@"
