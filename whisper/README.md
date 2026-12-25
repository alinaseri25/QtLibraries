# whisper (`WhisperStreamingEngine`)

Streaming speech-to-text engine built on **whisper.cpp**. It captures 16 kHz mono
microphone audio into a ring buffer, runs a sliding-window inference on a worker
thread, applies simple silence detection, and emits a finalized sentence when the
recognised text stabilizes. Called "streaming" because it runs continuously rather
than transcribing files.

## Files

| File                        | Class                    | Purpose                              |
|-----------------------------|--------------------------|--------------------------------------|
| `WhisperCaptureEngine.h`    | `WhisperStreamingEngine` | Public API, state enum, buffers      |
| `WhisperCaptureEngine.cpp`  | `WhisperStreamingEngine` | Capture, ring buffer and inference   |

> The class is named `WhisperStreamingEngine` even though the files are named
> `WhisperCaptureEngine.*`. The `.cpp` includes the header via the relative path
> `"../../QtLibraries/whisper/WhisperCaptureEngine.h"` — keep that directory
> layout or fix the include when copying these files.

## Requirements

- **whisper.cpp** built as a library, with its public header `whisper.h`
  available on the include path (the code calls `whisper_init_from_file_with_params`,
  `whisper_full`, `whisper_full_n_segments`, `whisper_full_get_segment_text`).
- Qt Multimedia + Qt Core (`QAudioSource`, `QMediaDevices`, `QThread`, `QTimer`).
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.
- A GGML/GGUF Whisper model file (e.g. `ggml-base.bin`).

## Integration

```cmake
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/whisper
    ${WHISPER_CPP_DIR}            # directory containing whisper.h
)
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/whisper/WhisperCaptureEngine.cpp
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::Multimedia whisper)
```

## States (`EngineState`)

| Value | Meaning |
|-------|---------|
| `Idle` | Not running. |
| `LoadingModel` | A model is being loaded. |
| `Ready` | Model loaded; `start()` may be called. |
| `Running` | Capturing and running inference. |
| `Error` | Loading or capture failed. |

## API

### Slots

| Member | Description |
|--------|-------------|
| `void requestDeviceList()` | Emit `availableDevices` with each input device id. |
| `void selectDevice(const int &id)` | Select an input device by its numeric id, or `-1` for the system default. |
| `void loadModel(const QString &path)` | Load a Whisper model file; sets `Ready` or `Error`. |
| `void start()` | Open the selected device (16 kHz, mono, `Int16`) and start inference. |
| `void stop()` | Stop capture, clear buffers and reset to `Idle`. |

There is no public `setState()`; callers react to `stateChanged`.

### Signals

| Signal | Meaning |
|--------|---------|
| `stateChanged(EngineState state)` | The engine state changed. |
| `finalSentence(const QString &sentence)` | A stabilized transcription segment. |
| `errorOccurred(const QString &error)` | An error occurred. |
| `availableDevices(const QStringList &devices)` | Reply to `requestDeviceList()`. |

## Example

```cpp
auto *engine = new WhisperStreamingEngine(this);

connect(engine, &WhisperStreamingEngine::stateChanged, this,
        [](WhisperStreamingEngine::EngineState s) { qDebug() << "state" << int(s); });
connect(engine, &WhisperStreamingEngine::finalSentence, this,
        [](const QString &text) { qDebug() << "text:" << text; });
connect(engine, &WhisperStreamingEngine::errorOccurred, this,
        [](const QString &e) { qWarning() << e; });

engine->requestDeviceList();
engine->selectDevice(-1);                      // default mic
engine->loadModel("/path/to/ggml-base.bin");
engine->start();
// ...
engine->stop();
```

## Behaviour notes and gotchas

- **Threading.** The object moves itself to a private `QThread` (`worker`) in the
  constructor, and the inference timer also lives there. Call the public slots via
  the event loop (queued/signal-slot) rather than directly from another thread.
- **Audio format.** Capture is always requested as **16000 Hz, mono, `Int16`**;
  samples are converted to `float` and stored in a ring buffer.
- **Ring buffer.** `ringMaxSamples = 16000 * 10` (10 s). The inference window and
  step are `16000 * 2` (2 s); inference runs at roughly 5 Hz (`inferenceTimer`
  interval 200 ms) and only when a full step of new samples is available.
- **Stabilization.** A segment is finalized only when two consecutive inference
  passes produce identical text (`segmentIsStable`), which avoids emitting chaotic
  partial output. The `windowSamples`/`stepSamples`/`silenceFramesRequired` defaults
  are set for a 16 kHz stream.
- **Silence detection** computes the average absolute amplitude and tracks silent
  frames against `silenceThreshold` (0.015); the result is currently logged rather
  than gating emission.
- `loadModel()` must be called before `start()`; `start()` errors out unless the
  state is `Ready` and a device is selected.

