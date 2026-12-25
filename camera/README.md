# camera (`Camera`)

Qt Multimedia wrapper that selects either a **local camera** (`QCamera`) or a
**network stream / media file** (`QMediaPlayer`) and forwards decoded video
frames to a `QVideoSink`. It exposes a small lifecycle state machine, a device
enumeration helper, frame-rate reporting, optional auto-reconnect, and a
thread-safe single-frame hand-off so consumers can process frames without copying.

## Files

| File         | Class                                    | Purpose                                    |
|--------------|------------------------------------------|--------------------------------------------|
| `camera.h`   | `Camera`, `CameraFrame`, `CameraState`   | Public API and frame/state types           |
| `camera.cpp` | `Camera`                                 | Device/stream handling and frame delivery  |

## Requirements

- Qt Multimedia: `Qt6::Multimedia` (`QCamera`, `QMediaCaptureSession`,
  `QVideoSink`, `QMediaPlayer`, `QMediaDevices`).
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/camera/camera.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/camera
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::Multimedia)
```

## Types

### `CameraState` (enum)

| Value      | Meaning |
|------------|---------|
| `Starting` | A camera or stream is being prepared. |
| `Running`  | The source is active and delivering frames. |
| `Stopping` | The active source is shutting down. |
| `Stopped`  | Nothing is active. |
| `Error`    | The source reported an error. |

### `CameraFrame`

Reusable frame descriptor. `videoFrame` holds the current `QVideoFrame`; helpers
`width()`, `height()` and `isValid()` delegate to it. `std::atomic<bool> inProgress`
is the hand-off guard: a consumer sets it to `true` while using the frame and back
to `false` when done, and the producer drops frames while it is `true`.

## API

### Slots

| Member | Description |
|--------|-------------|
| `void camerListRequest()` | Re-scan local cameras and emit `cameraListResponse`. |
| `void cameraSelected(int index, bool autoReconnect = false)` | Select a camera by index. |
| `void cameraSelected(int index, bool reconnect, const QSize &size, const QByteArray &expectedId)` | Select a camera, optionally requiring a specific resolution and a stable device id. |
| `void cameraSelected(const QString &url, bool autoReconnect = false)` | Select a media URL (network or file) for playback. |
| `void setVideoSink(QVideoSink *sink = nullptr)` | Use an external sink, or `nullptr` to create an internal one. |
| `void startCamera()` | Start the selected source when the state is `Starting`. |
| `void pauseCamera()` | Pause the active source. |
| `void stopCamera()` | Stop the active source and release resources. |

### Signals

| Signal | Meaning |
|--------|---------|
| `cameraListResponse(const QVariantList &cameras)` | Reply to `camerListRequest()`. Each map has `description`, `id`, `position`, `sizes` and `deviceKey`. |
| `newFrameRecieved(CameraFrame *frame)` | A new video frame is available (pointer valid until the slot returns). |
| `reportFrameRate(int fps)` | Measured frames per second for the last 1 s interval. |
| `cameraStatusChanged(CameraState state, const QString &description)` | The lifecycle state changed. |

## Example

```cpp
auto *cam = new Camera(this);

connect(cam, &Camera::cameraListResponse, this, [](const QVariantList &list) {
    for (const QVariant &v : list) qDebug() << v.toMap()["description"];
});
connect(cam, &Camera::cameraStatusChanged, this, [](CameraState s, const QString &d) {
    qDebug() << "state" << int(s) << d;
});
connect(cam, &Camera::newFrameRecieved, this, [](CameraFrame *frame) {
    if (!frame->isValid()) return;
    frame->inProgress = true;          // pause the producer
    // ... consume frame->videoFrame ...
    frame->inProgress = false;         // release
});

cam->camerListRequest();
cam->cameraSelected(0, /*autoReconnect=*/true);
cam->startCamera();
```

## Behaviour notes and gotchas

- **State machine.** `startCamera()`/`pauseCamera()` only act when the object is in
  the expected state (`Starting` / `Running`). Invalid transitions are ignored.
- **Format selection.** When a resolution is requested, the format with that exact
  resolution and the highest frame rate is chosen (or selection fails). Without a
  request, the highest-resolution format with `>= 30 fps` is used.
- **Frame hand-off.** Frames are delivered on the sink's thread (normally the GUI
  thread) by `processFrame()`. Set `frame->inProgress = true` while processing; if a
  new frame arrives while it is `true` it is dropped, which prevents latency build-up.
- **Media playback** loops forever (`QMediaPlayer::Infinite`); on `EndOfMedia` it
  rewinds to position 0.
- **Auto-reconnect** (`autoReconnect = true`) re-selects the same source on a media
  error; otherwise `stopCamera()` is called.
- `stopCamera()` disconnects all signals from the `QCamera` and waits briefly
  (`QThread::msleep`) between teardown steps — do not call it from a hot path.

