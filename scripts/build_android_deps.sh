#!/usr/bin/env bash
# Cross-build the Android x86 dependencies used by the Option B APK:
#   - SDL2 shared library + headers (libSDL2.so)
#   - FFmpeg static libraries with the Bink demuxer/decoders
#
# Outputs stay outside the repository (default: ../android-deps) and are
# referenced through TOD_SDL2_ROOT / TOD_FFMPEG_ROOT by the Gradle project.
#
# Usage:
#   ANDROID_NDK_HOME=/path/to/ndk scripts/build_android_deps.sh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
DEPS_ROOT="${TOD_ANDROID_DEPS:-$REPO_ROOT/../android-deps}"
API_LEVEL="${TOD_ANDROID_API:-24}"
SDL2_VERSION="${SDL2_VERSION:-2.30.9}"
FFMPEG_VERSION="${FFMPEG_VERSION:-6.1.1}"

if [[ -z "${ANDROID_NDK_HOME:-}" ]]; then
    echo "ANDROID_NDK_HOME must point to the Android NDK (r26+)" >&2
    exit 1
fi
if [[ ! -f "$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" ]]; then
    echo "invalid ANDROID_NDK_HOME: $ANDROID_NDK_HOME" >&2
    exit 1
fi

HOST_TAG="linux-x86_64"
NDK_BIN="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST_TAG/bin"
TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake"
mkdir -p "$DEPS_ROOT"

fetch() {
    local url="$1" dest="$2"
    if [[ ! -f "$dest" ]]; then
        echo "downloading $(basename "$dest")"
        curl -L --fail -o "$dest" "$url"
    fi
}

# --- SDL2 ---------------------------------------------------------------
SDL2_TAR="$DEPS_ROOT/SDL2-$SDL2_VERSION.tar.gz"
SDL2_SRC="$DEPS_ROOT/SDL2-$SDL2_VERSION"
SDL2_BUILD="$DEPS_ROOT/build-sdl2-android-x86"
SDL2_PREFIX="$DEPS_ROOT/sdl2-android-x86"
fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL2_VERSION/SDL2-$SDL2_VERSION.tar.gz" "$SDL2_TAR"
if [[ ! -d "$SDL2_SRC" ]]; then
    tar xzf "$SDL2_TAR" -C "$DEPS_ROOT"
fi
cmake -S "$SDL2_SRC" -B "$SDL2_BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE" \
    -DANDROID_ABI=x86 \
    -DANDROID_PLATFORM="android-$API_LEVEL" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$SDL2_PREFIX" \
    -DSDL_SHARED=ON \
    -DSDL_STATIC=OFF \
    -DSDL_TEST=OFF \
    -DSDL_TESTS=OFF \
    -DSDL_EXAMPLES=OFF \
    -DSDL_VULKAN=ON \
    -DSDL_OPENGL=ON \
    -DSDL_OPENGLES=ON
cmake --build "$SDL2_BUILD" -j"$(nproc)"
cmake --install "$SDL2_BUILD"

# --- FFmpeg -------------------------------------------------------------
FFMPEG_TAR="$DEPS_ROOT/ffmpeg-$FFMPEG_VERSION.tar.xz"
FFMPEG_SRC="$DEPS_ROOT/ffmpeg-$FFMPEG_VERSION"
FFMPEG_BUILD="$DEPS_ROOT/build-ffmpeg-android-x86"
FFMPEG_PREFIX="$DEPS_ROOT/ffmpeg-android-x86"
fetch "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz" "$FFMPEG_TAR"
if [[ ! -d "$FFMPEG_SRC" ]]; then
    tar xf "$FFMPEG_TAR" -C "$DEPS_ROOT"
fi
mkdir -p "$FFMPEG_BUILD"
cd "$FFMPEG_BUILD"
"$FFMPEG_SRC/configure" \
    --prefix="$FFMPEG_PREFIX" \
    --target-os=android \
    --arch=x86 \
    --cpu=i686 \
    --enable-cross-compile \
    --cc="$NDK_BIN/i686-linux-android$API_LEVEL-clang" \
    --cxx="$NDK_BIN/i686-linux-android$API_LEVEL-clang++" \
    --ar="$NDK_BIN/llvm-ar" \
    --ranlib="$NDK_BIN/llvm-ranlib" \
    --nm="$NDK_BIN/llvm-nm" \
    --strip="$NDK_BIN/llvm-strip" \
    --sysroot="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST_TAG/sysroot" \
    --disable-programs \
    --disable-doc \
    --disable-network \
    --disable-autodetect \
    --disable-avdevice \
    --disable-avfilter \
    --disable-postproc \
    --disable-swresample \
    --disable-everything \
    --enable-demuxer=bink \
    --enable-decoder=bink \
    --enable-decoder=binkaudio_dct \
    --enable-decoder=binkaudio_rdft \
    --enable-parser=bink \
    --enable-protocol=file \
    --enable-swscale \
    --enable-static \
    --disable-shared \
    --enable-pic \
    --disable-asm \
    --extra-cflags="-O2 -fPIC"
make -j"$(nproc)"
make install

echo "SDL2 prefix:   $SDL2_PREFIX"
echo "FFmpeg prefix: $FFMPEG_PREFIX"
