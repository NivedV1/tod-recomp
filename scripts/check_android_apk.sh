#!/usr/bin/env bash
# Static packaging checks for the Android x86 debug APK (A7).
#
# Usage:
#   scripts/check_android_apk.sh [path/to/app-debug.apk]
#
# Verifies that the APK ships only the compatibility-layer native libraries
# and Android resources (no game data), that the ABI filter is x86 only, and
# that the repository itself tracks no game binaries or extracted assets.
# Run it from the repository root after `assembleDebug`.
set -euo pipefail

APK="${1:-android/app/build/outputs/apk/debug/app-debug.apk}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

fail=0
note() { printf 'ok:   %s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*" >&2; fail=1; }

if [[ ! -f "$APK" ]]; then
    echo "APK not found: $APK" >&2
    exit 1
fi

listing="$(unzip -Z1 "$APK")"
game_ext='\.(naz|main|mission|fragment|playerdata|ogg|bik|bik2|dll|exe|dpc|wav|zip|rar|7z|msi|cab)$'
expected_natives='^lib/x86/(libSDL2|libmain|libc\+\+_shared)\.so$'

# --- No game data in the APK ----------------------------------------------
if grep -Eiq "$game_ext" <<< "$listing"; then
    bad "APK contains game asset/binary files:"
    grep -Ei "$game_ext" <<< "$listing" >&2
else
    note "no game asset/binary extensions in the APK"
fi

if grep -Eiq '(^|/)assets/' <<< "$listing"; then
    bad "APK contains an assets/ directory (should be none):"
    grep -Ei '(^|/)assets/' <<< "$listing" >&2
else
    note "no assets/ directory in the APK"
fi

# --- Only the expected native libraries, x86 only -------------------------
natives="$(grep -E '^lib/' <<< "$listing" || true)"
unexpected="$(grep -Ev "$expected_natives" <<< "$natives" || true)"
if [[ -n "$unexpected" ]]; then
    bad "unexpected native library in the APK:"
    printf '%s\n' "$unexpected" >&2
fi
if grep -Ev '^lib/x86/' <<< "$natives" | grep -q .; then
    bad "non-x86 native libraries present (abiFilters must be x86 only)"
else
    note "native libraries are x86 only: $(tr '\n' ' ' <<< "$natives")"
fi
for lib in lib/x86/libSDL2.so lib/x86/libmain.so lib/x86/libc++_shared.so; do
    if grep -Fxq "$lib" <<< "$natives"; then
        note "present: $lib"
    else
        bad "missing native library: $lib"
    fi
done

# --- Manifest expectations ------------------------------------------------
aapt="$(command -v aapt2 || true)"
if [[ -z "$aapt" ]]; then
    for candidate in "${ANDROID_HOME:-}/build-tools"/*/aapt2 \
                     "${ANDROID_SDK_ROOT:-}/build-tools"/*/aapt2; do
        [[ -x "$candidate" ]] && aapt="$candidate"
    done
fi
if [[ -n "$aapt" ]]; then
    badging="$("$aapt" dump badging "$APK")"
    if grep -q "native-code: 'x86'" <<< "$badging"; then
        note "manifest declares native-code: x86"
    else
        bad "manifest native-code is not x86 only: $(grep -i 'native-code' <<< "$badging" || echo 'none')"
    fi
    pkg="$(sed -n "s/^package: name='\([^']*\)'.*/\1/p" <<< "$badging")"
    if [[ "$pkg" == "com.todrecomp.compat" ]]; then
        note "package id: $pkg"
    else
        bad "unexpected package id: ${pkg:-<none>}"
    fi
    if grep -q "launchable-activity: name='com.todrecomp.compat.TodActivity'" <<< "$badging"; then
        note "launchable activity: com.todrecomp.compat.TodActivity"
    else
        bad "launchable activity is not com.todrecomp.compat.TodActivity"
    fi
else
    echo "note: aapt2 not found; skipped manifest checks" >&2
fi

# --- The repository must not track game data ------------------------------
cd "$REPO_ROOT"
tracked="$(git ls-files)"
if grep -Eiq "$game_ext" <<< "$tracked"; then
    bad "repository tracks game asset/binary files:"
    grep -Ei "$game_ext" <<< "$tracked" >&2
else
    note "repository tracks no game asset/binary files"
fi
if grep -Eiq '\.(so|a|o|apk|aab)$' <<< "$tracked"; then
    bad "repository tracks build outputs:"
    grep -Ei '\.(so|a|o|apk|aab)$' <<< "$tracked" >&2
else
    note "repository tracks no build outputs (.so/.a/.o/.apk)"
fi

if [[ "$fail" -ne 0 ]]; then
    echo "" >&2
    echo "packaging checks failed" >&2
    exit 1
fi
echo ""
echo "packaging checks passed: $APK"
