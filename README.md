# QtLibraries

A collection of small, **project-independent** Qt libraries and helpers, each in
its own folder. Drop the sources you need into any Qt Widgets / Qt Quick /
console / Android / Windows / Linux project. Every folder has its own `README.md`
with the full API, build snippet, and behaviour notes.

## Libraries

| Folder | Library | Module(s) | Platforms | What it does |
|--------|---------|-----------|-----------|--------------|
| `JalaliDate/` | `QDATEJALALI` | Core | all | Gregorian ⇆ Jalali/Shamsi conversion with Persian/English month & weekday names. |
| `QMLFastImageView/` | `FastImageItem` | Quick | all | QML scene-graph item that displays high-rate `QImage` frames with frame dropping. |
| `appManager/` | `AppManager` | Core, Gui | Android | List/launch/uninstall installed apps and open system settings (Kotlin bridge). |
| `audioControl/` | `AudioControl` | Core | Android, Win, Linux | Control system output volume and mute (native backends). |
| `camera/` | `Camera` | Multimedia | all | Local camera or media-URL capture, forwarding frames to a `QVideoSink`. |
| `dahua/` | `DahuaDoorController` | Network | all | Send Dahua door-unlock CGI requests with HTTP Digest auth. |
| `pjsip/` | (native bundle) | — | Win, Linux, Android | Prebuilt PJSIP headers + static libraries for the PJSUA2 C++ API. |
| `pjsipConfigManager/` | `PjSipConfigManager` | Core | all | Read/write/edit Asterisk `pjsip.conf` (extensions, transports, key/values). |
| `saveKeyProtocol/` | `SaveKeyProtocol` | Core, Qml | all | Parse/encode the SaveKey smart-home bus protocol (keys, thermostats). |
| `serialCommunication/` | `SerialCommunication` | SerialPort | all | Open a serial port, emit received bytes, drain a TX queue. |
| `sipClient/` | `SipClient` | Core + PJSIP | Win, Linux, Android | Qt SIP service over PJSUA2: register, make/answer/hang up a call. |
| `tuyProject/` | `TuyaDevicesClient`, `TuyaLocalClient`, `TuyaQrCode` | Core, Gui, Network (+ OpenSSL) | all | Tuya QR login + device discovery, and LAN-only local control. |
| `vosk/` | `VoiceEngine`, `VoskModelManager`, `GrammerModel` | Core, Multimedia | all | Qt wrappers around the Vosk speech recognition SDK. |
| `whisper/` | `WhisperStreamingEngine` | Core, Multimedia + whisper.cpp | all | Streaming microphone speech-to-text with whisper.cpp. |

Also at the repository root:

- `packetStructs.hpp` — shared wire-format definitions for the local-server JSON
  protocol: `DataHeader` (packed 16-byte header), `EquipmentType`, `MessageType`,
  `Errors`, `States` enums, plus the `startByte`/`jsonVersion` constants.

## Typical wiring

A complete device/serial stack often combines several of these:

```
serialCommunication ──bytes──► saveKeyProtocol ──signals──► app UI
        ▲                                                    │
        └──────────── sendRawData ◄── request slots ◄────────┘

camera ──frames──► QMLFastImageView (in QML)
sipClient ──uses──► pjsip (native bundle)
```

## Conventions

- All classes use `Q_OBJECT`, so **enable AUTOMOC** in the consuming project
  (`set(CMAKE_AUTOMOC ON)`).
- Most classes are **not** `QML_ELEMENT`; register them manually with
  `qmlRegisterType` / `setContextProperty` unless a README says otherwise.
- Runtime debug logging in `sipClient`, `vosk`, `tuyProject` and `whisper` is
  gated behind environment variables (`FEYZI_SIP_DEBUG`, `FEYZI_VOICE_DEBUG`,
  `FEYZI_TUYA_DEBUG`) set to `1`.
- CMake snippets in the per-library READMEs assume this repository sits next to
  your project as `../QtLibraries`.

