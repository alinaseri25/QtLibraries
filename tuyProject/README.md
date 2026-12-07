# TuyaQtDevices and Local LAN Control

An asynchronous Qt library that follows the QR login and device discovery flow
in `tuya-device-sharing-sdk` 0.2.15. It uses Qt Network for I/O and OpenSSL
Crypto for the SDK's AES-GCM and HMAC operations.

## Build

Requires CMake 3.16+, C++17, Qt Core and Network (Qt 5.15+ or Qt 6), and
OpenSSL Crypto.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Use

Create `TuyaDevicesClient` on the Qt thread that owns the UI/event loop, then
connect its signals before calling `start()`:

```cpp
auto *tuya = new TuyaDevicesClient(this);
connect(tuya, &TuyaDevicesClient::qrCodeReady, this,
        [this](const QString &, const QString &payload) {
            // Display payload as a QR image. The user scans it in Smart Life.
        });
connect(tuya, &TuyaDevicesClient::devicesReady, this,
        [](const QString &json) { /* consume Devices_json */ });
connect(tuya, &TuyaDevicesClient::errorOccurred, this,
        [](const QString &message, int code) { /* show error */ });

tuya->start(clientId, smartLifeUserCode); // defaults: "haauthorize", "tuyaSmart"
```

`clientId` is the sharing integration's app ID. `smartLifeUserCode` is read in
the Tuya or Smart Life app under Account and Security. `schema` identifies the
sharing app registration; `qrScheme` is the app prefix encoded in the QR value
(`smartlife` or `tuyaSmart`, default `tuyaSmart`). The QR token is polled automatically. Once the
user approves it, the library loads device metadata and datapoint
specifications. Device state is not requested from the cloud.

The `devicesReady` signal contains an indented JSON array. Each entry exposes
`name`, `id`, `key`, `ip`, `product_id`, and `raw`. The `raw` object includes the
full device response and the SDK enrichment fields. Treat this output as
sensitive because it contains local device keys.

The library also provides `TuyaQrCode.h` for rendering the QR payload as a
`QImage`:

```cpp
#include <TuyaQrCode.h>

const QImage qrImage = makeTuyaQrImage(qrPayload);
```

The QR encoder currently supports UTF-8 payloads up to 104 bytes. It returns a
null image if the payload is too long.

To route all Tuya requests through a proxy, configure the client before
starting a login:

```cpp
tuya->setProxyConfiguration(true, QStringLiteral("http"),
                            QStringLiteral("proxy.example.com"), 8080,
                            username, password);
```

The supported proxy types are `http` (also used for HTTPS through CONNECT) and
`socks5`. Pass `false` for `enabled` to bypass the proxy. This setting belongs
to this client instance and does not change proxy behavior for other Qt network
clients in the application.

All network work is asynchronous. Keep the Qt event loop running. Call
`cancel()` to stop an active QR or device-fetch operation.

`TuyaLocalClient` is a separate LAN-only class for datapoint metadata,
commands, and local status learning. It consumes the saved device JSON and
connects directly to each device IP on TCP port 6668 using its local key. It
does not read or write device state through the Tuya cloud. The cloud client
above is only for account QR authorization and refreshing the local device
metadata/key export.

The current local wire implementation supports protocol 3.3. Devices using
protocol 3.4/3.5 need their session-key handshake implemented before they can
be controlled locally. The export must include each device's LAN IP, 16-byte
local key, protocol version, and specification datapoints. Keep the JSON file
private because it contains device keys.
