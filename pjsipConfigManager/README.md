# pjsipConfigManager (`PjSipConfigManager`)

A structured reader/writer for Asterisk's `pjsip.conf`. Instead of editing text by
hand, callers add, edit or remove extensions (endpoint + auth + aor), transports,
and arbitrary section key/values, then save the file. A helper can also reload
Asterisk over the CLI.

## Files

| File                      | Class                | Purpose                                   |
|---------------------------|----------------------|-------------------------------------------|
| `pjsipconfigmanager.h`    | `PjSipConfigManager`, `PjSipExtension`, `PjSipTransport` | Models and API |
| `pjsipconfigmanager.cpp`  | `PjSipConfigManager` | Parse, edit and serialize logic           |

## Requirements

- Qt Core (`QFile`, `QTextStream`, `QRegularExpression`, `QProcess`).
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.
- For `reloadAsterisk()`: the `asterisk` binary available in `PATH`.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/pjsipConfigManager/pjsipconfigmanager.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/pjsipConfigManager
)
target_link_libraries(app PRIVATE Qt6::Core)
```

## Data models

### `PjSipExtension`

`number`, `username`, `password`, `callerId`, `context` (`"internal"`),
`enabled`, `disabledContext` (`"disabled-extensions"`), `videoEnabled`,
`customCodecs` (`QStringList`; overrides the template codecs when non-empty),
`maxContacts` (default 1).

Adding/editing an extension writes three linked sections:
`[number](endpoint-template)`, `[number](auth-template)`, `[number](aor-template)`.
Disabling an extension switches its endpoint `context` to `disabledContext`.
Enabling video sets `max_audio_streams`, `max_video_streams` and default
`allow = h264` / `allow = vp8`.

### `PjSipTransport`

`name`, `protocol` (`udp`/`tcp`/`tls`/`ws`/`wss`), `bind` (default
`0.0.0.0:5060`), `localNetOnly`, plus TLS fields: `certFile`, `privKeyFile`,
`caListFile`, `tlsMethod`, `verifyClient`, `verifyServer`.

## API

### File operations

| Member | Description |
|--------|-------------|
| `bool load(const QString &filePath = QString())` | Parse the file into sections. |
| `bool save(const QString &filePath = QString())` | Serialize back to disk (adds a banner above each extension). |
| `bool reloadAsterisk()` | Runs `asterisk -rx "pjsip reload"`. |

### Extensions

`addExtension`, `editExtension`, `removeExtension`, `containsExtension`,
`getExtension`, `extensionList`, `setExtensionEnabled`, `isExtensionEnabled`,
`setExtensionVideoSupport`.

### Transports

`addTransport`, `editTransport`, `removeTransport`, `getTransport`,
`transportList`.

### Generic sections and templates

`setConfigValue`, `addConfigValue`, `getConfigValue`, `getConfigValues`,
`removeConfigKey`, `removeConfigValuesByKey`, `removeSection`, `setGlobalSetting`,
`setTemplateSetting`, `addTemplate`.

### Signals

`loaded`, `saved`, `extensionAdded/Modified/Removed`, `extensionStateChanged`,
`transportAdded/Modified/Removed`, `configChanged(section, key, value)`,
`errorOccurred(QString)`. The last error is also returned by `lastError()`.

## Example

```cpp
PjSipConfigManager cfg(QStringLiteral("/etc/asterisk/pjsip.conf"));
cfg.load();

PjSipExtension ext;
ext.number = "1001";
ext.password = "s3cret";
ext.videoEnabled = true;
ext.customCodecs = { "ulaw", "alaw", "h264" };
if (cfg.addExtension(ext)) {
    cfg.save();
    cfg.reloadAsterisk();
}
```

## Behaviour notes and gotchas

- Section lookup is **case-insensitive** for both name and key.
- `addConfigValue()` appends a duplicate key (useful for repeated `allow = ...`
  lines); `setConfigValue()` replaces the first match or appends if absent.
- `editExtension`/`editTransport` are implemented as remove + add, so all three
  sections are rewritten in place of the originals.
- Serialization preserves the raw lines of untouched sections and injects a
  comment banner before the first endpoint of each extension.
- Template sections use the type marker `!` (`[name](!)`), which is how
  `setTemplateSetting`/`addTemplate` store reusable defaults.

