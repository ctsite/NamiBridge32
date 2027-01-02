#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the SDKs for HomeKit and Matter at the versions of sdk_versions.sh, in
# $NB_SDK_DIR (default ~/esp): esp-homekit-sdk, esp-matter and, for its build,
# nb-matter-python. Only the SLZB-MR5U's firmware needs them, and Matter's takes
# over 6 GB and half an hour. ESP-IDF's environment must be set (README.md).
#
#   tools/setup_sdks.sh               both
#   tools/setup_sdks.sh --homekit     without Matter
#
# What is there already at the right version is left alone.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
. "$here/sdk_versions.sh"
dir="${NB_SDK_DIR:-$HOME/esp}"
case "${1:-}" in
    ""|--homekit) ;;
    *) sed -n '4,14p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
[ -n "${IDF_PATH:-}" ] || { echo "IDF_PATH is not set: source ESP-IDF's export.sh first" >&2; exit 2; }
mkdir -p "$dir"

# <url> at <commit> in <folder>, without its history. One with changes of somebody's
# is never touched.
at_commit() {
    local url="$1" to="$2" commit="$3"
    [ "$(git -C "$to" rev-parse HEAD 2>/dev/null)" != "$commit" ] || return 0
    if [ -d "$to/.git" ]; then
        if [ -n "$(git -C "$to" status --porcelain --untracked-files=no)" ]; then
            echo "$to has changes and isn't at $commit: move it away first" >&2
            exit 1
        fi
    elif [ -e "$to" ]; then
        echo "$to is there and isn't a clone: move it away first" >&2
        exit 1
    else
        git init -q "$to"
        git -C "$to" remote add origin "$url"
    fi
    git -C "$to" fetch -q --depth 1 origin "$commit"
    git -C "$to" -c advice.detachedHead=false checkout -q --detach FETCH_HEAD
}

homekit="$dir/esp-homekit-sdk"
at_commit https://github.com/espressif/esp-homekit-sdk.git "$homekit" "$NB_HOMEKIT_COMMIT"
git -C "$homekit" submodule update -q --init --recursive --depth 1
echo "esp-homekit-sdk ${NB_HOMEKIT_COMMIT:0:7} in $homekit"
[ "${1:-}" != --homekit ] || exit 0

matter="$dir/esp-matter"
chip="$matter/connectedhomeip/connectedhomeip"
packages="$chip/.environment/cipd/packages"
at_commit https://github.com/espressif/esp-matter.git "$matter" "$NB_MATTER_COMMIT"
if [ ! -x "$packages/pigweed/gn" ] || [ ! -d "$packages/zap" ]; then
    git -C "$matter" submodule update -q --init --depth 1
    (cd "$chip" && ./scripts/checkout_submodules.py --platform esp32 "$(uname | tr '[:upper:]' '[:lower:]')" --shallow)
    # Only its tools: gn, and zap. Its own script puts packages into ESP-IDF's Python as
    # well, which other projects use, so they get a place of their own below.
    (cd "$chip" && set +eu && . scripts/bootstrap.sh -p all,esp32)
fi
[ -x "$packages/pigweed/gn" ] || { echo "Matter's tools are not in $packages" >&2; exit 1; }
python="$dir/nb-matter-python"
if [ "$(cat "$python/.is" 2>/dev/null)" != "$NB_MATTER_PYTHON" ]; then
    rm -rf "$python"
    # shellcheck disable=SC2086 # several
    python3 -m pip install -q --no-deps --target "$python" $NB_MATTER_PYTHON
    echo "$NB_MATTER_PYTHON" > "$python/.is"
fi
echo "esp-matter ${NB_MATTER_COMMIT:0:7} ($NB_MATTER_BRANCH) in $matter"
