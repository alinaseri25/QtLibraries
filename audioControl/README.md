# audioControl (`AudioControl`)

Cross-platform Qt/C++ class that controls the **system output** (render) volume
and mute state. Each platform uses its native audio stack, and unsupported
platforms (or systems with no working backend) report failure instead of throwing.

## Backends

| Platform | Backend |
|----------|---------|
| Android  | Kotlin bridge `ir.feyzi.localServer.AudioControlBridge` |
| Windows  | Core Audio `IAudioEndpointVolume` on the default render endpoint |
| Linux    | PulseAudio/PipeWire (`pactl`), then PipeWire (`wpctl`), then ALSA (`amixer`) — first working tool wins |

On Linux the first available tool is detected once and cached; if a subsequent
command fails the cache is cleared so the next call re-detects (useful when the
audio server comes up after the app starts).

## Files

| File                | Class          | Purpose                                   |
|---------------------|----------------|-------------------------------------------|
| `audiocontrol.h`    | `AudioControl` | Public API                                |
| `audiocontrol.cpp`  | `AudioControl` | Per-platform implementations and detection|

## Requirements

- Qt Core.
- Windows: link the Core Audio system libraries (`ole32`, `uuid`); the GUIDs are
  defined locally so the MinGW/MSVC GUID import library is not required.
- Android: the `AudioControlBridge` Kotlin class with these **static** methods:

  ```kotlin
  fun increaseVolume(context: Context): Int
  fun decreaseVolume(context: Context): Int
  fun getVolume(context: Context): Int          // 0..100, or -1 on error
  fun setMuted(context: Context, muted: Boolean): Boolean
  fun toggleMute(context: Context): Boolean
  fun isMuted(context: Context): Boolean
  ```

- Linux: one of `pactl`, `wpctl` or `amixer` present in `PATH` at runtime.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/audioControl/audiocontrol.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/audioControl
)
target_link_libraries(app PRIVATE Qt6::Core)

if(WIN32)
    target_link_libraries(app PRIVATE ole32)
endif()
```

Expose it to QML (it is not a `QML_ELEMENT`):

```cpp
qmlRegisterType<AudioControl>("com.feyzi.audio", 1, 0, "AudioControl");
```

## API

| Member | Description |
|--------|-------------|
| `static bool isSupported()` | `true` on Android, Windows and Linux; `false` elsewhere. |
| `Q_INVOKABLE bool increaseVolume()` | Raise volume by one step. Returns `true` on success. |
| `Q_INVOKABLE bool decreaseVolume()` | Lower volume by one step. |
| `Q_INVOKABLE bool setMuted(bool muted)` | Set mute state. |
| `Q_INVOKABLE bool toggleMute()` | Toggle mute state. |
| `Q_INVOKABLE int currentVolume() const` | Volume percentage `0..100`, or `-1` on failure. |
| `Q_INVOKABLE bool isMuted() const` | `true` when the output is muted. |

## Behaviour notes and gotchas

- Each increase/decrease changes the volume by a fixed **5 %** step
  (`volumeStepPercent`), clamped to `0..100` on Windows.
- `currentVolume()` returns `-1` (and `isMuted()` returns `false`) when no backend
  is available or the tool call fails — callers should treat these as "unknown".
- Linux tool calls run synchronously with short timeouts (1 s to start, 1.5 s to
  finish). Volume operations are rare, so blocking briefly keeps ordering simple;
  avoid calling them from a hot loop.
- All methods are safe to call from the GUI thread.

