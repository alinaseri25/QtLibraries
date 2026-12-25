# saveKeyProtocol (`SaveKeyProtocol`)

Frame codec for the **SaveKey** smart-home bus. It parses an incoming byte stream
into typed packets (key/actuator state, scenario, keys report, thermostat status),
validating each frame with an additive 8-bit checksum, and it encodes request
packets for keys, thermostats and thermostat configuration. It is transport
agnostic — feed it the bytes from `serialCommunication` and send its output back.

## Files

| File                   | Class              | Purpose                                       |
|------------------------|--------------------|-----------------------------------------------|
| `savekeyprotocol.h`    | `SaveKeyProtocol`, `SaveKey` namespace, frame structs | Enums, structs, API |
| `savekeyprotocol.cpp`  | `SaveKeyProtocol`  | Stream parser and request encoder             |

## Requirements

- Qt Core and Qt QML (`Q_NAMESPACE`, `Q_ENUM_NS`, `qmlRegisterUncreatableMetaObject`).
- `Q_OBJECT` is used, so **AUTOMOC must be enabled**.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/saveKeyProtocol/savekeyprotocol.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/saveKeyProtocol
)
target_link_libraries(app PRIVATE Qt6::Core Qt6::Qml)
```

Register the types with QML before loading QML that uses the enums:

```cpp
SaveKeyProtocol::registerQmlTypes();   // module "com.savekey.protocol", 1.0
```

## Protocol model

All structs are `#pragma pack(1)`. The `SaveKey` namespace defines the enums:

| Enum | Values / purpose |
|------|------------------|
| `HeaderType` | `Key` (0x11), `Thermostat` (0x01), `Curtain` (0x13) — frame start byte. |
| `KeyNum` | Keys (`Key01`..`Key07`), sensors (`Sen01`..`Sen06`), curtain commands (`Open/Stop/Close` 1–3), `Valve1`, fans (`Fan1`..`Fan3`). |
| `KeyState` | `Reqoff`/`ReqOn` (requests), `ResOff`/`ResOn` (reports). |
| `ThermostatState` | `Off`, `Heater`, `Cool`, `constantTemp`, `floorHeating`, `fastHeat`, `freshDry`, `dry`, `StateNoChange`. |
| `FanState` | `One`/`Two`/`Three`, `Auto`, `FanNoChange`. |

The parser recognises **KeyHeader** (5 bytes), **ScenarioHeader** (8 bytes),
**KeysReport** (11 bytes), and **ThermostatHeader** (11 bytes) by frame length and
checksum. `KeysReport` expands the `keys` and `sens` bitmasks into individual
`keysResponse` emissions per bit.

## API

### Signals

| Signal | Meaning |
|--------|---------|
| `sendRawData(const char *data, int length)` | An encoded request packet to write to the transport. |
| `keysResponse(int ID, SaveKey::KeyState state, SaveKey::KeyNum KeySelect)` | A key/sensor/actuator state frame was parsed. |
| `thermostatsResponse(int ID, SaveKey::ThermostatState state, SaveKey::FanState fan, int setPoint, int currentTemp, int fanSpeed, int valveState)` | A thermostat status frame was parsed (`fanSpeed`/`valveState` decoded from one byte). |

### Slots

| Member | Description |
|--------|-------------|
| `void onDataReceived(const QByteArray &currentBuffer)` | Append received bytes and schedule parsing. |
| `void onKeyStateRequest(uint8_t deviceId, SaveKey::HeaderType header, SaveKey::KeyState state, SaveKey::KeyNum key)` | Encode and emit a key/actuator request. |
| `void onThermostatSwitchOnOffRequest(uint8_t deviceId, SaveKey::KeyState state)` | Encode and emit a thermostat on/off command. |
| `void onThermostatConfigurationRequest(uint8_t deviceId, SaveKey::ThermostatState state, SaveKey::FanState fanState, uint8_t tempSetPoint)` | Encode and emit a thermostat configuration command. |

## Example

```cpp
auto *proto = new SaveKeyProtocol(this);

// Transport wiring (e.g. SerialCommunication)
connect(serial, &SerialCommunication::newDataReceived,
        proto, &SaveKeyProtocol::onDataReceived);
connect(proto, &SaveKeyProtocol::sendRawData,
        serial, &SerialCommunication::addRawDataToSend);

connect(proto, &SaveKeyProtocol::keysResponse, this,
        [](int id, SaveKey::KeyState s, SaveKey::KeyNum k) { /* update UI */ });
connect(proto, &SaveKeyProtocol::thermostatsResponse, this,
        [](int id, SaveKey::ThermostatState st, SaveKey::FanState fan, int set, int cur, int fs, int vv) {
            /* update thermostat UI */
        });

proto->onKeyStateRequest(1, SaveKey::Key, SaveKey::ReqOn, SaveKey::Key01);
```

## Behaviour notes and gotchas

- Parsing is **deferred**: `onDataReceived()` restarts a 50 ms timer and the buffer
  is parsed when it fires, so a burst is decoded once.
- The input buffer is capped at **100 bytes**; on overflow the oldest bytes are
  dropped.
- Frames are validated by an additive checksum (sum of all bytes except the last,
  truncated to 8 bits). On mismatch the parser shifts one byte and retries, which
  resynchronises after noise.
- Structs are cast directly from the buffer, so alignment and endianness follow the
  packed wire layout — do not add padding.

