# pjsip (prebuilt Python-free PJSIP native bundle)

This folder is **not** a Qt library. It vendors **prebuilt PJSIP 2.x static
libraries and headers** so projects (notably `sipClient`) can link the PJSUA2
C++ SIP stack without building PJSIP from source. It ships binaries for Windows
(MinGW x86_64), Linux (x86_64) and Android (`arm64-v8a`, `armeabi-v7a`).

> The libraries are architecture- and toolchain-specific static archives. Rebuild
> the bundle from the matching PJSIP source if you need a different compiler, ABI
> or PJSIP version than the one checked in here.

## Layout

| Path | Contents |
|------|----------|
| `include/` | PJSIP headers for desktop (Windows/Linux). Entry points: `pjsua2.hpp`, `pjsua.h`, `pjlib.h`. |
| `androidInclude/` | Same headers, generated for the Android NDK build. |
| `lib/windows-x86_64/` | MinGW x86_64 static libs, suffix `-x86_64-w64-mingw32`. |
| `lib/linux-x86_64/` | Linux x86_64 static libs, suffix `-x86_64-pc-linux-gnu` (plus the MinGW build). |
| `lib/android-arm64-v8a/` | Android arm64 static libs, suffix `-aarch64-unknown-linux-android`. |
| `lib/android-armeabi-v7a/` | Android arm (32-bit) static libs, suffix `-arm-unknown-linux-androideabi`. |
| `ExampleCMakeLists.txt` | Reference CMake snippet that links the whole set per platform. |

Library set (per platform): `pjsua2`, `pjsua`, `pjsip-ua`, `pjsip-simple`,
`pjsip`, `pjmedia-codec`, `pjmedia-videodev`, `pjmedia-audiodev`, `pjmedia`,
`pjnath`, `pjlib-util`, `pj`, plus bundled third-party codecs
(`webrtc`, `gsmcodec`, `resample`, `srtp`, `speex`, `ilbccodec`, `g7221codec`)
and `yuv` on Android.

## Using it

Include the headers and link the libraries with the correct suffix. The checked-in
`ExampleCMakeLists.txt` wires all three platforms; the Android and Windows paths
compute the suffix for you:

```cmake
set(PJSIP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../QtLibraries/pjsip" CACHE PATH "PJSIP root")
target_include_directories(app PRIVATE ${PJSIP_ROOT}/include)
```

On **Windows / Android** the example appends the toolchain triple to every library
name; on **Linux** it links bare names, so make sure the files next to
`${PJSIP_ROOT}/lib/linux-x86_64` match the names you link (the archives carry the
`-x86_64-pc-linux-gnu` suffix, so either add that suffix or symlink the files).
Always append the platform/system libraries (e.g. `ws2_32 wsock32 ole32 dsound
winmm iphlpapi avrt` on Windows, `OpenSLES log android m` on Android,
`pthread dl m` on Linux).

## Consumer

`sipClient` (`../sipClient`) is the ready-made Qt wrapper built on top of this
bundle. If you only need SIP calling from Qt/QML, use that class and link this
bundle underneath it rather than using PJSUA2 directly.

## Notes and gotchas

- All archives are **static**; there is no shared `.so`/`.dll` to ship, but you
  must link every transitive library and its codec/third-party dependencies.
- `pjsua2.hpp` includes `<pjsua2.hpp>`; adding `${PJSIP_ROOT}/include` to the
  include path is enough for the C++ API.
- On MinGW, `pjsua2.hpp` conflicts with the Unicode string macros; see the
  workaround documented in `../sipClient/README.md`.

