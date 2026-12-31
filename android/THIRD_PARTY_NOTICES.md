# Third-party notices for the Android x86 build

This file records the licences of the third-party components that the Android
debug APK (`com.todrecomp.compat`) links or embeds, and the obligations that
follow from them. It does **not** grant any rights to *Total Overdose* itself:
the game is proprietary, is not included in this repository or in the APK, and
must be copied to the device by the user from a copy they own.

The compatibility layer (`compat/`) is our own code and is not covered here.

## Components in the APK

| Component | Version | Licence | How it is used |
| --- | --- | --- | --- |
| SDL 2 | 2.30.9 | zlib | `lib/x86/libSDL2.so` (prebuilt, `libSDL2.so` from `TOD_SDL2_ROOT`) plus the vendored Java wrapper `android/app/src/main/java/org/libsdl/app/` |
| FFmpeg (libavformat/libavcodec/libavutil/libswscale) | 6.1.1 | LGPL-2.1-or-later | Static libraries linked into `lib/x86/libmain.so`; Bink demuxer/decoders, Bink video and Ogg/Vorbis audio |
| libc++ | NDK r26c (`26.3.11579264`) | Apache-2.0 with LLVM exceptions | `lib/x86/libc++_shared.so` (shared C++ runtime, `ANDROID_STL=c++_shared`) |
| Gradle wrapper | 8.7 | Apache-2.0 | `android/gradle/wrapper/gradle-wrapper.jar` (build tool, committed for reproducible builds) |

Everything else in the APK is our own code, Android framework resources, or
generated launcher icons.

## SDL 2 (zlib licence)

SDL is used under the zlib licence: <https://github.com/libsdl-org/SDL/blob/SDL2/LICENSE.txt>.
The zlib licence requires that the origin of the software is not misrepresented
and that altered source versions be marked as such. We do not modify SDL; it is
built unmodified by `scripts/build_android_deps.sh`. The vendored Java files
under `android/app/src/main/java/org/libsdl/app/` are unmodified copies from the
same release.

## FFmpeg (LGPL-2.1-or-later)

FFmpeg is configured by `scripts/build_android_deps.sh` with:

```
--disable-programs --disable-doc --disable-network --disable-autodetect
--disable-avdevice --disable-avfilter --disable-postproc --disable-swresample
--disable-everything --enable-demuxer=bink --enable-decoder=bink
--enable-decoder=binkaudio_dct --enable-decoder=binkaudio_rdft
--enable-parser=bink --enable-protocol=file --enable-swscale
--enable-static --disable-shared --enable-pic --disable-asm
```

There is no `--enable-gpl`, `--enable-version3` or `--enable-nonfree` flag, so
the resulting libraries are LGPL-2.1-or-later only (the build's `config.h`
records `FFMPEG_LICENSE "LGPL version 2.1 or later"`, `CONFIG_GPL 0`,
`CONFIG_VERSION3 0`). Combined with SDL (zlib) and our code this stays
LGPL-compatible.

Because FFmpeg is linked **statically** into `libmain.so`, LGPL section 6
applies. The repository satisfies it by providing everything needed to relink
the library:

- the FFmpeg source is unmodified upstream 6.1.1 and is fetched by
  `scripts/build_android_deps.sh` (the exact URL/version is in that script);
- the build recipe, flags and NDK version are in the same script;
- all of our object code that goes into `libmain.so` ships as source in
  `compat/`, so the built `libmain.so` can be replaced with a relinked version.

Distributors of a binary APK must therefore also make the FFmpeg source (or a
written offer for it) available alongside the APK, and must not add GPL-only
FFmpeg components without switching the whole work to GPL.

## No game data

`scripts/check_android_apk.sh` verifies that the APK contains no `.naz`,
`.main`, `.mission`, `.fragment`, `.bik`, `.ogg`, `.dll`, `.exe` or other game
files and no `assets/` directory, and that the repository tracks no such files
and no build outputs. Re-run it after every packaging change:

```
scripts/check_android_apk.sh android/app/build/outputs/apk/debug/app-debug.apk
```

## Dependency build provenance

The prebuilt trees are produced by `scripts/build_android_deps.sh` with the
NDK and versions listed above. They are intentionally kept outside the
repository (`../android-deps/`) and are never committed, together with the
build tree `../build-option-b/`.
