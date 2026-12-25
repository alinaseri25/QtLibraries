# serialCommunication (`SerialCommunication`)

Qt Serial Port worker that opens a serial device for reading and writing, emits
received bytes as soon as they arrive, and drains a FIFO transmit queue on a short
timer. It is deliberately transport-only: no framing or checksum logic lives here
(pair it with `saveKeyProtocol` for that).

## Files

| File                        | Class                 | Purpose                          |
|-----------------------------|-----------------------|----------------------------------|
| `serialcommunication.h`     | `SerialCommunication` | Public API, error enum, signals  |
| `serialcommunication.cpp`   | `SerialCommunication` | Port handling and TX/RX loop     |

## Requirements

- Qt Serial Port: `Qt6::SerialPort` (`QSerialPort`) plus Qt Core.
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.

## Integration

```cmake
find_package(Qt6 REQUIRED COMPONENTS Core SerialPort)

target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/serialCommunication/serialcommunication.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/serialCommunication
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::SerialPort)
```

## API

### Error / state enum (`SerialCommunicationErrors`)

| Value | Meaning |
|-------|---------|
| `NoError` | No error. |
| `SerialPortClosed` | The port is closed (e.g. data queued while not open). |
| `ConfiqurationChanged` | The active configuration changed; the port was closed. |
| `FailedToOpenPort` | The port could not be opened. |
| `SerialPortError` | `QSerialPort` reported an error. |

### Slots

| Member | Description |
|--------|-------------|
| `void setPortDetails(const QString &portName, uint32_t baudRate)` | Store the port name and baud rate. Closes the port first if open; fixes the frame to 8 data bits, no parity. |
| `void startCapture()` | Open the port for read/write. |
| `void stopCapture()` | Close the port and release the `QSerialPort` object. |
| `void checkState()` | Clear the last error and emit the current open/closed state. |
| `void addRawDataToSend(const char *data, int length)` | Copy bytes into the transmit queue and (re)start the flush timer. |

### Signals

| Signal | Meaning |
|--------|---------|
| `newDataReceived(const QByteArray &currentBuffer)` | Newly received bytes from the port. |
| `portStateChanged(bool state, SerialCommunicationErrors hasError = NoError, const QString &errMessage = QString())` | Port state changed or an error occurred (`state == true` means open). |

## Example

```cpp
auto *serial = new SerialCommunication(this);

connect(serial, &SerialCommunication::newDataReceived, this,
        [](const QByteArray &bytes) { /* feed to a protocol parser */ });
connect(serial, &SerialCommunication::portStateChanged, this,
        [](bool open, SerialCommunication::SerialCommunicationErrors err, const QString &msg) {
            qDebug() << "open:" << open << "err:" << int(err) << msg;
        });

serial->setPortDetails(QStringLiteral("/dev/ttyUSB0"), 115200);
serial->startCapture();
serial->addRawDataToSend(packet.constData(), packet.size());
```

## Behaviour notes and gotchas

- The `QSerialPort` and its signals are created **lazily** on the first
  configuration/open call, not in the constructor.
- Transmit flushing uses a 5 ms timer (`sendDataTimer`) that stops when the queue is
  empty and restarts when new data is queued, so bursts are coalesced.
- If data is queued while the port is closed, the queue is cleared and a
  `SerialPortClosed` state is reported.
- The declared `maxBufferSize` (1024) is currently unused; incoming bytes are
  emitted immediately via `readAll()` rather than buffered internally.
- `stopCapture()` deletes the `QSerialPort` object (`deleteLater`), which is
  recreated on the next `setPortDetails()`/`startCapture()`.

