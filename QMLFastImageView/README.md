# QMLFastImageView (`FastImageItem`)

A minimal QML scene-graph item that pushes `QImage` frames to the GPU as fast as
possible. It is designed for live video frames (for example those emitted by the
`camera` library) arriving at high rates: `FastImageItem` double-buffers frames,
uploads a texture with `QSGTexture`, and **drops frames** while a paint-node
update is still in flight so latency stays bounded.

## Files

| File                | Class           | Purpose                                         |
|---------------------|-----------------|-------------------------------------------------|
| `fastimageitem.h`   | `FastImageItem` | Public API and frame buffers                    |
| `fastimageitem.cpp` | `FastImageItem` | `updatePaintNode` texture upload and frame swap |

## Requirements

- Qt Quick (`QQuickItem`, `QSGSimpleTextureNode`, `QSGTexture`). Works with Qt 6
  and with Qt 5 versions that expose the same scene-graph API.
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/QMLFastImageView/fastimageitem.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/QMLFastImageView
)
target_link_libraries(app PRIVATE Qt6::Quick)
```

The class is **not** annotated with `QML_ELEMENT`, so register it manually before
loading any QML:

```cpp
#include <QtQml>
#include "fastimageitem.h"

qmlRegisterType<FastImageItem>("FastImageView", 1, 0, "FastImageItem");
```

## API

| Member | Description |
|--------|-------------|
| `Q_INVOKABLE void setImage(const QImage &image)` | Queue a frame for display. Must be called from the GUI thread; null images are ignored. Frames arriving while an update is pending are dropped. |

## QML example

```qml
import QtQuick
import FastImageView

FastImageItem {
    id: view
    anchors.fill: parent
}

Connections {
    target: camera                       // a Camera instance
    function onNewFrameRecieved(frame) {
        view.setImage(frame.toImage())    // convert the QVideoFrame and push it
        frame.inProgress = false          // release the frame for the producer
    }
}
```

## Behaviour notes and gotchas

- `setImage()` only accepts frames when `QThread::currentThread() == qApp->thread()`.
  Calls from worker threads are silently ignored — marshal them onto the GUI
  thread first.
- Back-pressure is intentional: `m_updatePending` and the atomic `m_rendering`
  flag cause frames to be skipped while the scene graph is consuming the previous
  one. This keeps the UI responsive under a flood of frames but means the newest
  image can be skipped.
- The item owns and deletes its own `QSGTexture` (`setOwnsTexture(false)`). Do not
  attach a texture created elsewhere to its node.
- The frame is copied into an internal back buffer (`image.copy()`), so the caller
  may reuse or free the source `QImage` immediately after the call.

