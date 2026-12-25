# sipClient (`SipClient`)

A Qt-facing SIP service built on **PJSUA2** (PJSIP's C++ API). It wraps endpoint
lifecycle, account registration, and a single-call workflow (make / answer / hang
up), marshalling every PJSUA2 worker-thread callback onto the object's Qt thread so
signals are always delivered on the owning thread. Audio is routed to the local
speaker and microphone automatically when a call's audio media becomes active.

## Files

| File           | Class(es)                   | Purpose                                   |
|----------------|-----------------------------|-------------------------------------------|
| `sipclient.h`  | `SipClient`, `MyCall`, `MyAccount` | Public API and PJSUA2 callback adapters |
| `sipclient.cpp`| `SipClient`, `MyCall`, `MyAccount` | Endpoint/account/call management         |

## Requirements

- The vendored PJSIP bundle in `../pjsip` (`pjsua2.hpp` + static libraries).
- Qt Core. `Q_OBJECT` is used, so **AUTOMOC must be enabled**.
- Link the whole PJSIP library set plus system libs — see `../pjsip/README.md`
  and `../pjsip/ExampleCMakeLists.txt`.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/sipClient/sipclient.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/sipClient
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/pjsip/include
)
# then link the PJSIP libs per platform (see pjsip/ExampleCMakeLists.txt)
```

## API

### Lifecycle

| Member | Description |
|--------|-------------|
| `bool initEndpoint(int listenPort = 5060, bool enableVideo = true)` | Create, configure and start the PJSUA2 endpoint. Returns `true` if already ready. |
| `void destroyEndpoint()` | Hang up the tracked call, shut down the account and destroy the endpoint. |

### Account & registration

| Member | Description |
|--------|-------------|
| `bool registerAccount(QString sipServer, QString username, QString password, int sipPort = 5060)` | Create the account and request registration. A `true` return means local account creation succeeded; registration status arrives via `registrationStateChanged`. |
| `void unregisterAccount()` | Request unregistration of the current account. |

### Calls (single-call design)

| Member | Description |
|--------|-------------|
| `void makeCall(const QString &destExtension, bool withVideo = false)` | Start an outgoing call to `destExtension` on the configured server. |
| `void answerCall(int callId = -1)` | Answer the tracked call. A non-matching `callId` is rejected. |
| `void hangupCall(int callId = -1)` | Hang up / decline the tracked call. |
| `void onMakeCallRequested(QString destExtension, bool withVideo)` | Qt slot forwarding to `makeCall()`. |
| `void onHangupRequested()` | Qt slot forwarding to `hangupCall()`. |

### Signals

| Signal | Meaning |
|--------|---------|
| `endpointInitialized(bool success, QString message)` | Endpoint init finished. |
| `registrationStateChanged(bool registered, int statusCode, QString reason)` | Account registration changed. |
| `incomingCallReceived(int callId, QString remoteUri)` | A call is ringing. |
| `callStateChanged(int callId, QString stateText, int lastStatusCode)` | Call state changed. |
| `callMediaActive(int callId, bool hasAudio, bool hasVideo)` | Media became active (`hasAudio`/`hasVideo`). Video frames are attached separately. |
| `errorOccurred(QString errorMessage)` | A SIP operation or callback failed. |

## Example

```cpp
auto *sip = new SipClient(this);

connect(sip, &SipClient::registrationStateChanged, this,
        [](bool ok, int code, const QString &reason) { qDebug() << "reg" << ok << code << reason; });
connect(sip, &SipClient::incomingCallReceived, this,
        [sip](int id, const QString &uri) { sip->answerCall(id); });
connect(sip, &SipClient::callStateChanged, this,
        [](int id, const QString &state, int code) { qDebug() << id << state << code; });

sip->initEndpoint(5060, /*enableVideo=*/true);
sip->registerAccount("sip.example.com", "1001", "s3cret");
sip->makeCall("1002");
```

## Behaviour notes and gotchas

- **Single active call.** Only one call is tracked at a time (`m_currentCall`). The
  `callId` parameters exist for API compatibility; passing a mismatching ID is
  rejected so a stale UI cannot act on the wrong call.
- **Thread marshalling.** `MyCall`/`MyAccount` callbacks run on PJSUA2 threads; the
  `notify*` helpers use `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` so all
  public signals fire on the `SipClient` thread.
- **Shared state** (endpoint, account, call) is guarded by a file-static
  `std::mutex`, serializing the Qt thread and PJSUA2 threads. Error signals are
  emitted *outside* the mutex to avoid deadlocks with direct-connected slots.
- **MinGW/Unicode.** On `_WIN32` without MSVC, the header temporarily `#undef`s the
  `UNICODE`/`_UNICODE` macros around `<pjsua2.hpp>` (PJSIP and Qt string functions
  conflict) and restores them afterwards. Keep the include order as-is.
- **Diagnostics.** PJSUA2 logging is off by default. Start the app with
  `FEYZI_SIP_DEBUG=1` to enable the full trace.
- `initEndpoint` sets `uaConfig.mainThreadOnly = false` so PJSUA2 may use its own
  worker threads; if init throws, the partially created library is destroyed so a
  retry does not hit `PJ_EBUSY`.
- **Video** detection is reported via `callMediaActive`, but injecting frames from
  the Qt `Camera` class is not wired up in this build.

