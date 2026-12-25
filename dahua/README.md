# dahua (`DahuaDoorController`)

Small Qt Network client for **Dahua** access-control devices. It sends the CGI
"open door" request over HTTP using HTTP Digest authentication and reports the
result asynchronously through a signal and/or a callback. No UI thread is blocked.

## Files

| File                       | Class                  | Purpose                        |
|----------------------------|------------------------|--------------------------------|
| `dahuadoorcontroller.h`    | `DahuaDoorController`  | Public API                     |
| `dahuadoorcontroller.cpp`  | `DahuaDoorController`  | Request build and reply handling |

## Requirements

- Qt Network (`QNetworkAccessManager`, `QNetworkReply`, `QAuthenticator`) and
  Qt Core. Link `Qt6::Network`.
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/dahua/dahuadoorcontroller.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/dahua
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::Network)
```

## How it works

The controller issues a `GET` to
`http://<host>:<port>/cgi-bin/accessControl.cgi?action=openDoor&channel=<n>`.
Credentials are supplied through the `QNetworkAccessManager::authenticationRequired`
signal, so HTTP Digest challenges are answered automatically. A request is
considered successful when the response body contains `OK` (case-insensitive).

## API

### Methods

| Member | Description |
|--------|-------------|
| `Q_INVOKABLE void openDoor(QString host, QString user, QString pass, int channel = 1, quint16 port = 80)` | Fire-and-forget request; result is reported through `doorResult`. |
| `void openDoor(QString host, QString user, QString pass, std::function<void(bool, const QString&)> callback, int channel = 1, quint16 port = 80)` | Same request; the callback is invoked on completion in addition to the signal. |

### Signals

| Signal | Meaning |
|--------|---------|
| `doorResult(bool success, const QString &message)` | Emitted when the request completes (`success == true` when the device answered `OK`). |

## Example

```cpp
auto *doors = new DahuaDoorController(this);

connect(doors, &DahuaDoorController::doorResult, this,
        [](bool ok, const QString &message) {
            qDebug() << (ok ? "unlocked" : "failed") << message;
        });

doors->openDoor("192.168.1.108", "admin", "secret", /*channel=*/1, /*port=*/80);
```

## Behaviour notes and gotchas

- Requests run asynchronously; keep the Qt event loop running.
- Credentials are stored per request on the instance (`m_currentUser` /
  `m_currentPass`) and reused for that request's authentication challenge. Do not
  interleave two `openDoor` calls on the same instance with different credentials.
- A **5-second transfer timeout** is set on each request.
- Any non-`OK` body, HTTP error or network error fails the call and the raw
  response is surfaced in the `message` (and logged with `qDebug`/`qWarning`).

