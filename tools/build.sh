#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the firmware for one board:
#
#   tools/build.sh zbgw03|zbbpro|mr5u|emulator|emulator-s3 [idf.py arguments, default: build]
#
# ESP-IDF's environment must be set (see README.md). The build directory and
# its sdkconfig are $NB_BUILD_ROOT/<board>, default ~/esp/build/namibridge32,
# outside the source tree. NB_OPTIONS adds settings to the board's for one
# build, e.g. NB_OPTIONS=CONFIG_NB_BLUETOOTH_KEYS=y; give such a build a
# $NB_BUILD_ROOT of its own, or a release would take it from there. The
# sdkconfig is written again whenever one of the defaults files or a Kconfig
# changed, told by a checksum, not by their times.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
board="${1:-}"
defaults="$root/boards/sdkconfig.$board"
if [ -z "$board" ] || [ ! -f "$defaults" ]; then
    echo "usage: tools/build.sh zbgw03|zbbpro|mr5u|emulator|emulator-s3 [idf.py arguments]" >&2
    exit 2
fi
shift
if [ -z "${IDF_PATH:-}" ]; then
    echo "IDF_PATH is not set: source ESP-IDF's export.sh first" >&2
    exit 2
fi
out="${NB_BUILD_ROOT:-$HOME/esp/build/namibridge32}/$board"
mkdir -p "$out"
options="$out/sdkconfig.options"
printf '%s\n' ${NB_OPTIONS:-} > "$options"
# Without the project's private key the image isn't signed, and bridges take it only
# with "Official Versions Only" off. What it asks of the next one stays the same:
# the project's signature, so it can go back to an official version at any time.
if grep -q '^CONFIG_IDF_TARGET="esp32s3"' "$defaults"; then
    target=esp32s3 key=keys/signing_key_rsa3072.pem    # nb_ota_slot.c knows its public half
else
    target=esp32 key=keys/signing_key_ecdsa.pem
fi
if [ ! -f "$root/$key" ]; then
    echo "No $key: this image will not be signed" >&2
    echo CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES=n >> "$options"
    [ $target = esp32s3 ] || echo "CONFIG_SECURE_BOOT_VERIFICATION_KEY=\"$root/certs/signing_key_public.bin\"" >> "$options"
fi
# HomeKit and Matter are SDKs of their own, for a board whose settings ask for them.
# NB_OPTIONS='CONFIG_NB_HOMEKIT=n CONFIG_NB_MATTER=n' builds without.
asks() { [ "$(cat "$defaults" "$options" | sed -n "s/^CONFIG_$1=//p" | tail -1)" = y ]; }
. "$root/tools/sdk_versions.sh"
sdks="${NB_SDK_DIR:-$HOME/esp}" with= more=
sdk() {
    if [ "$(git -C "$sdks/$1" rev-parse HEAD 2>/dev/null)" != "$2" ]; then
        echo "$board needs $1 at ${2:0:7} in $sdks. tools/setup_sdks.sh installs it there; NB_SDK_DIR says where it is" >&2
        exit 2
    fi
}
export NB_HOMEKIT=0 NB_MATTER=0
if asks NB_HOMEKIT; then
    sdk esp-homekit-sdk "$NB_HOMEKIT_COMMIT"
    export NB_HOMEKIT=1 HOMEKIT_PATH="$sdks/esp-homekit-sdk"
    with=$with-homekit more="$more;$root/boards/sdkconfig.homekit"
fi
if asks NB_MATTER; then
    sdk esp-matter "$NB_MATTER_COMMIT"
    export NB_MATTER=1 ESP_MATTER_PATH="$sdks/esp-matter"
    tools="$ESP_MATTER_PATH/connectedhomeip/connectedhomeip/.environment"
    export PATH="$PATH:$tools/cipd/packages/pigweed" ZAP_INSTALL_PATH="$tools/cipd/packages/zap" _PW_ACTUAL_ENVIRONMENT_ROOT="$tools"
    export PYTHONPATH="$sdks/nb-matter-python${PYTHONPATH:+:$PYTHONPATH}"
    with=$with-matter more="$more;$root/boards/sdkconfig.matter"
fi
from="$(cat "$root/sdkconfig.defaults" "$defaults" "$options" "$root"/components/*/Kconfig "$root"/boards/sdkconfig.{homekit,matter} | cksum) $with"
if [ "$from" != "$(cat "$out/sdkconfig.from" 2>/dev/null)" ]; then
    rm -f "$out/sdkconfig"
    echo "$from" > "$out/sdkconfig.from"
fi
[ $# -gt 0 ] || set -- build
# The component manager keeps what it fetched in the source tree and takes away
# what the other chip or SDK needs. So builds of one set run side by side, and those
# of another wait until they are done.
set="$target$with"
turns="${TMPDIR:-/tmp}/nb-build-$(echo "$root" | cksum | cut -d' ' -f1)" said=
mkdir -p "$turns"
trap 'rm -f "$turns/$set.$$"; [ "$(readlink "$turns.lock")" != $$ ] || rm -f "$turns.lock"' EXIT
while :; do
    touch "$turns/$set.$$"
    wait_for=
    for f in "$turns"/*; do
        case "${f##*/}" in "$set".*) continue ;; esac
        if kill -0 "${f##*.}" 2>/dev/null; then wait_for=1; else rm -f "$f"; fi
    done
    [ -n "$wait_for" ] || break
    rm -f "$turns/$set.$$"
    [ -n "$said" ] || echo "$board: waiting for a build that needs other components" >&2
    said=1
    sleep $((RANDOM % 3 + 1))
done
# The boards share most of their objects.
if command -v ccache >/dev/null; then
    export IDF_CCACHE_ENABLE=1
fi
idf() {
    idf.py -C "$root" -B "$out" -DSDKCONFIG="$out/sdkconfig" -DIDF_TARGET=$target \
        -DSDKCONFIG_DEFAULTS="$root/sdkconfig.defaults;$defaults$more;$options" -DNB_BOARD="$board" "$@"
}
# After another set, or a change of what is fetched, one build fetches it
# and the others wait: two at once take the files away from each other.
fetched() { echo "$set $(cat "$root"/main/idf_component.yml "$root"/components/*/idf_component.yml "$root"/dependencies.lock* 2>/dev/null | cksum)"; }
if [ "$(cat "$turns.for" 2>/dev/null)" != "$(fetched)" ] || [ ! -d "$root/managed_components" ]; then
    until ln -sn $$ "$turns.lock" 2>/dev/null; do
        kill -0 "$(readlink "$turns.lock")" 2>/dev/null || rm -f "$turns.lock"
        sleep 1
    done
    if [ "$(cat "$turns.for" 2>/dev/null)" != "$(fetched)" ] || [ ! -d "$root/managed_components" ]; then
        idf reconfigure
        fetched > "$turns.for"
    fi
    rm -f "$turns.lock"
fi
idf "$@"
# Tasmota offers its app slot less 4 KB to an upload, and that is the limit.
# With its one-slot layout our own update waits behind the running image, so
# two of them must fit (nb_ota_slot.c). A larger one is only for a bridge with
# two slots, which one with an older version gets from 0.11.0. Signed images
# grow in steps of 64 KB.
image="$out/namibridge32.bin"
if [ -f "$image" ] && [ $target = esp32s3 ]; then
    size=$(($(wc -c < "$image")))
    echo "$board: $size bytes, $((0x400000 - size)) below its slot"
elif [ -f "$image" ]; then
    size=$(($(wc -c < "$image")))
    limit=1896448 twice=1441792
    echo "$board: $size bytes, $((limit - size)) below the limit of an upload to Tasmota"
    if [ "$size" -gt "$limit" ]; then
        echo "The image is too large for Tasmota's app slot." >&2
        exit 1
    fi
    # test/emulator/test_update.py updates one with one slot.
    if [ "$size" -gt "$twice" ] && [ $board = emulator ]; then
        echo "The image is $((size - twice)) bytes too large to update itself with Tasmota's one-slot layout." >&2
        exit 1
    fi
    python3 - "$image" "$twice" <<'EOF'
import struct, sys
d = open(sys.argv[1], "rb").read()
at, used = 24, 24
for _ in range(d[1]):
    address, n = struct.unpack_from("<II", d, at)
    used += 8 + (n if address else 0)       # address 0 is padding
    at += 8 + n
left = int(sys.argv[2]) - used - 164
print("  %d bytes used, " % used + ("%d left before the one-slot layout can't update itself" % left if left >= 0 else "only for a bridge with two slots"))
EOF
fi
