# TuyaQtDevices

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
user approves it, the library loads homes, devices, specifications, local
status strategy and data-point report types.

The `devicesReady` signal contains an indented JSON array. Each entry exposes
`name`, `id`, `key`, `ip`, `product_id`, and `raw`. The `raw` object includes the
full device response and the SDK enrichment fields. Treat this output as
sensitive because it contains local device keys.

All network work is asynchronous. Keep the Qt event loop running. Call
`cancel()` to stop an active QR or device-fetch operation.
