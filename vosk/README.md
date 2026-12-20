# Vosk Qt Library (`QtLibraries/vosk`)

Reusable Qt 6 wrappers around the [Vosk](https://alphacephei.com/vosk/) speech
recognition SDK. Point your project at this folder and you get a ready-to-use
microphone capture + recognition engine and a dictionary (grammar) list model.

Everything here is **project independent** — it only needs Qt and the native
Vosk library. It is used by the `QMLVosk` app but can be dropped into any Qt
project (Widgets, Quick, console, Android, Windows, Linux, ...).

---

## Files

| File                 | Type              | Purpose                                                              |
|----------------------|-------------------|----------------------------------------------------------------------|
| `voiceengine.h/.cpp` | `VoiceEngine`     | Loads a Vosk model, captures audio with `QAudioSource`, emits results |
| `voskmodelmanager.h/.cpp` | `VoskModelManager` | Scans, selects and imports Vosk model folders/ZIP archives |
| `grammermodel.h/.cpp`| `GrammerModel`    | `QAbstractListModel` word/phrase dictionary for QML and C++          |
| `README.md`          | documentation     | This file                                                            |

> Note: the class is intentionally named `GrammerModel` (historical spelling).
> The typo is kept for source compatibility — do not rename it casually.

---

## Requirements

- **Qt 6** with `Core` and `Multimedia` modules (tested with Qt 6.12, works with 6.5+).
- **Vosk native SDK** (matching version, e.g. 0.3.45):
  - `vosk_api.h` (header, same for all platforms)
  - Linux: `libvosk.so`
  - Windows: `libvosk.dll` + import library (`libvosk.dll.a` / `vosk.lib`)
  - Android: `libvosk.so` per ABI inside `jniLibs`
- A **Vosk model folder** (for example `vosk-model-small-fa-0.5`).

Keep `vosk_api.h` and the native `libvosk` from the **same release**. A version
mismatch usually fails at link time or crashes on `vosk_model_new()`.

---

## Integration (CMake)

The two `.cpp` files use `Q_OBJECT`, so **AUTOMOC must be enabled**. If you add
them through `qt_add_executable` / `qt_add_library` / `qt_add_qml_module`
(`SOURCES ...`), Qt Creator / CMake enables it for you. In a plain project add:

```cmake
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Multimedia)

set(VOSK_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/vosk")
set(VOSK_NATIVE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../exLibes/voskLinux") # see below

target_include_directories(app PRIVATE
    ${VOSK_SRC_DIR}      # voiceengine.h / grammermodel.h
    ${VOSK_NATIVE_DIR}   # vosk_api.h
)

target_sources(app PRIVATE
    ${VOSK_SRC_DIR}/voiceengine.cpp
    ${VOSK_SRC_DIR}/grammermodel.cpp
)

target_link_libraries(app PRIVATE Qt6::Core Qt6::Multimedia)
```

### Linking the native Vosk library per platform

```cmake
if (WIN32 AND NOT ANDROID)
    target_link_directories(app PRIVATE ${VOSK_WINDOWS_DIR})
    target_link_libraries(app PRIVATE vosk.dll)
    add_custom_command(TARGET app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${VOSK_WINDOWS_DIR}/libvosk.dll $<TARGET_FILE_DIR:app>)

elseif (UNIX AND NOT ANDROID AND NOT APPLE)
    target_link_directories(app PRIVATE ${VOSK_LINUX_DIR})
    target_link_libraries(app PRIVATE vosk)
    set_target_properties(app PROPERTIES BUILD_RPATH "\$ORIGIN" INSTALL_RPATH "\$ORIGIN")
    add_custom_command(TARGET app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${VOSK_LINUX_DIR}/libvosk.so $<TARGET_FILE_DIR:app>)

elseif (ANDROID)
    add_library(vosk SHARED IMPORTED)
    set_target_properties(vosk PROPERTIES
        IMPORTED_LOCATION "${VOSK_ANDROID_DIR}/${ANDROID_ABI}/libvosk.so")
    target_link_libraries(app PRIVATE vosk)
endif()
```

On Linux/Windows the native library must be next to the executable at runtime
(that is what the `POST_BUILD` copies and `$ORIGIN` rpath solve).

The `QMLVosk` sample keeps the native libraries in `exLibes/voskLinux`,
`exLibes/voskWin`, `exLibes/voskAndroid` and the shared sources in
`QtLibraries/vosk`; see its `CMakeLists.txt` for a full working example.

---

## `VoskModelManager`

Scans a writable model directory plus bundled model locations, persists the
selected model, and imports new models from ZIP archives or folders on a
background thread. It needs `Qt6::CorePrivate` because ZIP extraction uses
`QZipReader`.

```cpp
auto *models = new VoskModelManager(this);
connect(models, &VoskModelManager::selectedModelChanged, this, [=]() {
    engine->initialize(models->selectedModel());
});
models->importModel("/path/to/vosk-model-small-fa-0.5.zip");
```

---

## `VoiceEngine`

Wraps `QAudioSource` (capture) + `libvosk` (recognition).

### Lifecycle

```text
new VoiceEngine  ->  initialize(modelPath)  ->  [enableGrammar(words)]  ->  start(deviceIndex)
                                                   ^                            |
                                                   |    finalResult / partialResult signals
                                                   |                            v
                                              disableGrammar()                 stop()
```

### API

| Member | Description |
|--------|-------------|
| `bool initialize(const QString &modelPath)` | Loads the model and creates the recognizer. Returns `false` on failure. Safe to call again (releases the previous model). |
| `bool start(int deviceIndex = -1)` | Starts capture. `-1` = system default device. Returns `false` if no device / init missing. No-op (`true`) if already running. |
| `void stop()` | Stops capture and releases the audio source. Does **not** free the model/recognizer. |
| `void enableGrammar(const QStringList &words)` | Rebuilds the recognizer with the given word list (grammar mode). Empty input is ignored. Keeps the previous recognizer on failure. |
| `void disableGrammar()` | Restores the full-model recognizer. |
| `QStringList audioDeviceNames()` | Human-readable names of all input devices (for a picker). |
| `QList<QAudioDevice> audioDevices() const` | Full `QAudioDevice` list. |
| `int defaultAudioDeviceIndex() const` | Index of the system default input, or `0`, or `-1` if none. |
| `QList<QAudioDevice> *getAudioDevices()` | Legacy accessor, returns the internal cached list. Prefer `audioDevices()`. |

### Signals

| Signal | Meaning |
|--------|---------|
| `finalResult(const QJsonDocument &doc)` | Endpoint detected. Read text with `doc.object().value("text").toString()`. |
| `partialResult(const QJsonDocument &doc)` | Live partial text. Read with `doc.object().value("partial").toString()`. |
| `audioDevicesChanged()` | Device list changed (hot-plug). Refresh your picker. |

> The JSON keys are the raw Vosk keys (`"text"` / `"partial"`). Do not look for
> `"text"` in a partial result — it will always be empty.

### C++ example

```cpp
#include "voiceengine.h"

auto *engine = new VoiceEngine(this);

connect(engine, &VoiceEngine::finalResult, this, [](const QJsonDocument &doc) {
    qDebug() << "final:" << doc.object().value("text").toString();
});
connect(engine, &VoiceEngine::partialResult, this, [](const QJsonDocument &doc) {
    qDebug() << "partial:" << doc.object().value("partial").toString();
});
connect(engine, &VoiceEngine::audioDevicesChanged, this, [engine]() {
    qDebug() << "inputs:" << engine->audioDeviceNames();
});

if (!engine->initialize("/path/to/vosk-model-small-fa-0.5")) {
    qWarning() << "model failed to load";
    return;
}

engine->enableGrammar({ "روشن", "خاموش" });          // optional: restrict vocabulary
engine->start(engine->defaultAudioDeviceIndex());    // 16 kHz mono Int16 capture

// later
engine->stop();
```

### Behaviour notes

- Capture is always requested as **16 kHz, mono, `Int16`** (Vosk requirement).
  Qt/`QAudioSource` (or the OS audio server) converts the device stream to this
  format, so `libvosk` always receives 16 kHz mono `Int16` bytes.
- `VoiceEngine` is **not** a `QML_ELEMENT`. Expose it to QML as a context
  property or through a thin wrapper (see `Backend` in the `QMLVosk` sample).
- Everything runs on the thread that created the object (normally the GUI
  thread); `readyRead` is delivered there. Do not call from other threads.
- Grammar mode needs a model that ships runtime graphs
  (`graph/HCLr.fst` + `graph/Gr.fst`, or the v1 layout). Without them Vosk logs
  `Runtime graphs are not supported by this model` and grammar has no effect.
- Grammar phrases are JSON strings; Vosk splits each phrase on spaces and
  **silently ignores words missing from the model vocabulary**. If all words are
  unknown, nothing can be recognized.
- `initialize()` calls `vosk_set_log_level(0)` (errors only). Raise it to `2`
  temporarily when debugging model loading.

---

## `GrammerModel`

A `QAbstractListModel` that stores words/phrases with a timestamp. It is the
"dictionary" used to build the Vosk grammar list. Requires only `QtCore`.

### Data model

| Role (C++) | Role (QML) | Content |
|------------|------------|---------|
| `DateTimeRole` | `dateTime` | Timestamp string (free format). |
| `StringValueRole` | `stringValue` | The word / phrase (trimmed). |

Also exposes `Q_PROPERTY(int count)` and the `countChanged()` signal.

### API

| Member | Description |
|--------|-------------|
| `int count()` / `bool isEmpty()` | Number of entries. |
| `bool addItem(dateTime, value)` | Adds an entry. Trims `value`, ignores empty values and case-insensitive duplicates. Returns `true` if added. |
| `void removeItem(int row)` | Removes one entry. |
| `void clear()` | Removes all entries. |
| `bool contains(const QString &value)` | Case-insensitive lookup. |
| `int indexOf(const QString &value)` | Row of the first match, or `-1`. |
| `QStringList toList() const` | All values in order — feed this to `VoiceEngine::enableGrammar()`. |
| `QString toJson() const` | Serialize to `[{"dateTime":"...","stringValue":"..."}]`. |
| `void loadFromJson(const QByteArray &/const QJsonDocument &)` | Replace contents from JSON. |
| `bool saveToFile(const QString &path) const` | Write UTF-8 JSON. |
| `bool loadFromFile(const QString &path)` | Read UTF-8 JSON. |

All `Q_INVOKABLE` members are usable directly from QML.

### QML example

```qml
import QtQuick
import QtQuick.Controls

ListView {
    width: 320
    height: 200
    model: grammerModel                       // exposed via setContextProperty
    delegate: Row {
        spacing: 8
        Text { text: stringValue; color: "white" }
        Text { text: dateTime;   color: "#888"  }
    }
}

// add / remove
grammerModel.addItem(Qt.formatDateTime(new Date(), "yyyy/MM/dd hh:mm:ss"), "روشن")
grammerModel.removeItem(index)
grammerModel.clear()
console.log(grammerModel.count)
```

Expose it once in `main.cpp`:

```cpp
GrammerModel *grammerModel = new GrammerModel(&app);
engine.rootContext()->setContextProperty("grammerModel", grammerModel);
```

### C++ example

```cpp
#include "grammermodel.h"

GrammerModel model;
model.addItem("2025/01/01 12:00:00", "روشن");
model.addItem("2025/01/01 12:00:01", "خاموش");

engine->enableGrammar(model.toList());   // {"روشن", "خاموش"}

model.saveToFile("/tmp/dictionary.json");
model.loadFromFile("/tmp/dictionary.json");
```

---

## Troubleshooting

**"Nothing is recognized"**

1. **Microphone signal.** The most common cause. A silent or clipped mic makes
   recognition impossible. Watch the peak level: constantly at ±32768 means the
   input is saturated (lower the mic gain in `alsamixer`/OS settings or use a
   different device); constantly near 0 means silence/muted mic.
2. **Wrong device.** Use `audioDeviceNames()` / `defaultAudioDeviceIndex()` and
   let the user pick explicitly.
3. **Grammar too strict.** In grammar mode only words that exist both in your
   list *and* in the model vocabulary can match. Try full-model mode first
   (`disableGrammar()`), then narrow down.
4. **Model failed to load.** `initialize()` returns `false` or the log shows
   `Folder '...' does not contain model files`.
5. **Text not shown in the UI.** Make sure you connect both `finalResult` and
   `partialResult` and read the right JSON key (`text` vs `partial`).

**`libvosk.so` / `libvosk.dll` not found at runtime**

- Copy it next to the executable (see the CMake snippet above) or set
  `LD_LIBRARY_PATH` (Linux) / `PATH` (Windows) to its folder.

**Android**

- Add `android.permission.RECORD_AUDIO` to the manifest and request it at
  runtime before calling `start()`.
- Put `libvosk.so` per ABI where the Gradle/CMake packaging picks it up.

---

## خلاصه فارسی

پوشه‌ی `QtLibraries/vosk` شامل دو کلاس مستقل و قابل‌استفاده‌ی مجدد است:

- **`VoiceEngine`** — لود مدل Vosk، ضبط میکروفون (۱۶kHz مونو Int16)، پخش نتایج
  به‌صورت سیگنال `finalResult` و `partialResult`، مدیریت گرامر، و لیست میکروفون‌های
  ورودی (`audioDeviceNames()` + سیگنال `audioDevicesChanged()`).
- **`GrammerModel`** — مدل لیست کلمات (دیکشنری) با APIهای
  `addItem / removeItem / clear / contains / indexOf / toList / toJson / saveToFile`
  و مناسب استفاده‌ی مستقیم در QML.

برای استفاده: فایل‌های `voiceengine.cpp` و `grammermodel.cpp` را به پروژه‌ات اضافه
کن (با `CMAKE_AUTOMOC ON`)، مسیر این پوشه و مسیر `vosk_api.h` را به include path
اضافه کن، کتابخانه‌ی native ویسک را لینک و کنار فایل اجرایی کپی کن، و یک مدل
ویسک بده به `initialize()`. نمونه‌ی کامل در پروژه‌ی `QMLVosk` موجود است.

نکته‌ی مهم: در حالت گرامر فقط کلماتی که هم در لیست تو و هم در دیکشنری مدل باشند
شناسایی می‌شوند؛ برای عیب‌یابی اول بدون گرامر (full model) تست کن.
