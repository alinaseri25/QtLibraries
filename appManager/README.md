# appManager (`AppManager`)

Qt/QML backend helper for **Android** application management. It lists installed
launchable apps, launches them, opens the system uninstall confirmation, and opens
the Android system settings screen. All platform work is delegated to a Kotlin
bridge so the Qt side stays portable and never blocks the UI thread: the app list
is scanned on a worker thread and published through a property.

> **Android only.** On desktop platforms `isSupported()` returns `false` and all
> queries return an empty list; launch/uninstall/settings calls fail fast.

## Files

| File             | Class        | Purpose                              |
|------------------|--------------|--------------------------------------|
| `appmanager.h`   | `AppManager` | QML-facing API and properties        |
| `appmanager.cpp` | `AppManager` | JNI bridge calls and background scan |

## Requirements

- Qt Core + Qt Gui (uses `QJniObject`, `QNativeInterface::QAndroidApplication`).
- On Android, a Kotlin bridge class named
  `ir.feyzi.localServer.AppManagerBridge` exposing these **static** methods:

  ```kotlin
  fun listInstalledApps(context: Context): String   // JSON array
  fun launchApp(context: Context, packageName: String): Boolean
  fun uninstallApp(context: Context, packageName: String): Boolean
  fun openSystemSettings(context: Context): Boolean
  ```

  `listInstalledApps` must return a JSON array of objects with the keys
  `package`, `label`, and `icon` (an absolute file path to the icon).

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/appManager/appmanager.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/appManager
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::Gui)
```

Expose it to QML (it is not a `QML_ELEMENT`):

```cpp
AppManager *appManager = new AppManager(&app);
engine.rootContext()->setContextProperty("appManager", appManager);
```

## API

### Properties

| Property  | Type           | Description |
|-----------|----------------|-------------|
| `apps`    | `QVariantList` | Most recently loaded list of maps `{ package, label, icon }` (`icon` is a `file://` URL, or empty). |
| `loading` | `bool`         | `true` while a background scan is running. |

### Methods

| Member | Description |
|--------|-------------|
| `static bool isSupported()` | `true` on Android, `false` otherwise. |
| `Q_INVOKABLE void refresh()` | Starts an asynchronous scan. No-op if a scan is already running. Emits `appsChanged()` when done. |
| `Q_INVOKABLE void launch(const QString &packageName)` | Launches the app. |
| `Q_INVOKABLE void uninstall(const QString &packageName)` | Opens the system uninstall confirmation. |
| `Q_INVOKABLE void openSystemSettings()` | Opens Android settings. |

### Signals

| Signal | Meaning |
|--------|---------|
| `appsChanged()` | The installed application list changed. |
| `loadingChanged()` | The loading state changed. |
| `errorOccurred(const QString &message)` | A scan or action failed. |
| `actionFinished(const QString &packageName, const QString &action, bool success)` | A launch/uninstall request was dispatched (`action` is `"launch"` or `"uninstall"`). |

## Behaviour notes and gotchas

- On Android the constructor connects to `QGuiApplication::applicationStateChanged`
  and **re-scans automatically** when the app returns to the foreground (after a
  launch or uninstall), so the list stays current.
- Icon paths are converted to `QUrl::fromLocalFile(...)` strings; a missing icon is
  reported as an empty string.
- Entries without a `package` value are skipped while parsing the bridge JSON.
- `applyApps()` and `setLoading()` are internal helpers called through the Qt event
  loop; the scan itself runs on `QThreadPool::globalInstance()`.

