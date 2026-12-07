#include "TuyaLocalClient.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMetaObject>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>
#include <QPointer>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <QTcpSocket>
#include <QTimer>

#include <openssl/evp.h>

namespace {
constexpr quint32 kFrameStart = 0x000055aa;
constexpr quint32 kFrameEnd = 0x0000aa55;
constexpr quint32 kDpQueryCommand = 0x0a;
constexpr quint32 kControlCommand = 0x07;
constexpr int kLocalPort = 6668;

QString jsonString(const QJsonValue &value)
{
    if (value.isString())
        return value.toString();
    if (value.isDouble())
        return QString::number(value.toDouble(), 'f', 1);
    return {};
}

quint32 crc32(const QByteArray &bytes)
{
    quint32 crc = 0xffffffff;
    for (unsigned char byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void appendU32(QByteArray &out, quint32 value)
{
    out.append(char((value >> 24) & 0xff));
    out.append(char((value >> 16) & 0xff));
    out.append(char((value >> 8) & 0xff));
    out.append(char(value & 0xff));
}

quint32 readU32(const char *data)
{
    return (quint32(quint8(data[0])) << 24)
        | (quint32(quint8(data[1])) << 16)
        | (quint32(quint8(data[2])) << 8)
        | quint32(quint8(data[3]));
}

QByteArray aesEcb(const QByteArray &input, const QByteArray &key, bool encrypt)
{
    if (key.size() != 16)
        return {};
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    QByteArray output(input.size() + EVP_MAX_BLOCK_LENGTH, '\0');
    int first = 0;
    int last = 0;
    const EVP_CIPHER *cipher = EVP_aes_128_ecb();
    const bool ok = (encrypt
        ? EVP_EncryptInit_ex(ctx, cipher, nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()), nullptr)
        : EVP_DecryptInit_ex(ctx, cipher, nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()), nullptr)) == 1
        && EVP_CIPHER_CTX_set_padding(ctx, 1) == 1
        && (encrypt
            ? EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char *>(output.data()), &first,
                                reinterpret_cast<const unsigned char *>(input.constData()), input.size())
            : EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(output.data()), &first,
                                reinterpret_cast<const unsigned char *>(input.constData()), input.size())) == 1
        && (encrypt
            ? EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(output.data()) + first, &last)
            : EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(output.data()) + first, &last)) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok)
        return {};
    output.resize(first + last);
    return output;
}

bool makeFrame(quint32 command, const QByteArray &payload, QByteArray *frame)
{
    frame->clear();
    appendU32(*frame, kFrameStart);
    appendU32(*frame, 1); // sequence number
    appendU32(*frame, command);
    appendU32(*frame, quint32(payload.size() + 8));
    *frame += payload;
    appendU32(*frame, crc32(*frame));
    appendU32(*frame, kFrameEnd);
    return true;
}

bool readFrame(QTcpSocket &socket, QByteArray *payload, quint32 *responseCommand,
               QString *error, int timeoutMs = 1500)
{
    QByteArray bytes;
    while (bytes.size() < 16) {
        if (!socket.waitForReadyRead(timeoutMs) && socket.bytesAvailable() == 0) {
            *error = QStringLiteral("No response from Tuya device on local port 6668");
            return false;
        }
        bytes += socket.readAll();
    }
    if (readU32(bytes.constData()) != kFrameStart) {
        *error = QStringLiteral("Invalid Tuya LAN frame header");
        return false;
    }
    const quint32 length = readU32(bytes.constData() + 12);
    if (length < 8 || length > 1024 * 1024) {
        *error = QStringLiteral("Invalid Tuya LAN frame length");
        return false;
    }
    const qsizetype total = 16 + qsizetype(length);
    while (bytes.size() < total) {
        if (!socket.waitForReadyRead(timeoutMs) && socket.bytesAvailable() == 0) {
            *error = QStringLiteral("Incomplete response from Tuya device");
            return false;
        }
        bytes += socket.readAll();
    }
    if (length < 12 || readU32(bytes.constData() + total - 4) != kFrameEnd) {
        *error = QStringLiteral("Invalid Tuya LAN frame trailer");
        return false;
    }
    const quint32 receivedCrc = readU32(bytes.constData() + total - 8);
    if (crc32(bytes.left(total - 8)) != receivedCrc) {
        *error = QStringLiteral("Tuya LAN response CRC check failed");
        return false;
    }
    const quint32 returnCode = readU32(bytes.constData() + 16);
    if (returnCode != 0) {
        *error = QStringLiteral("Tuya device returned local error %1").arg(returnCode);
        return false;
    }
    *responseCommand = readU32(bytes.constData() + 8);
    *payload = bytes.mid(20, qsizetype(length) - 12);
    return true;
}

bool exchange(const QString &ip, const QString &key, const QString &version,
              quint32 command, const QJsonObject &body, QJsonObject *response,
              QString *error, int timeoutMs = 1500)
{
    // Tuya protocol 3.4/3.5 requires a session-key handshake. Refuse it explicitly
    // until that handshake is implemented; never fall back to cloud commands.
    if (version != QStringLiteral("3.3")) {
        *error = QStringLiteral("Local Tuya protocol %1 is not supported yet (protocol 3.3 is supported)").arg(version);
        return false;
    }
    const QByteArray keyBytes = key.toUtf8();
    if (keyBytes.size() != 16) {
        *error = QStringLiteral("The saved Tuya local key is missing or is not 16 bytes");
        return false;
    }
    QByteArray requestPayload;
    if (command == kDpQueryCommand) {
        // DP_QUERY omits the clear version header but remains AES encrypted.
        requestPayload = aesEcb(QJsonDocument(body).toJson(QJsonDocument::Compact), keyBytes, true);
        if (requestPayload.isEmpty()) {
            *error = QStringLiteral("Could not encrypt the local Tuya status query");
            return false;
        }
    } else {
        const QByteArray encrypted = aesEcb(QJsonDocument(body).toJson(QJsonDocument::Compact), keyBytes, true);
        if (encrypted.isEmpty()) {
            *error = QStringLiteral("Could not encrypt the local Tuya request");
            return false;
        }
        requestPayload = QByteArrayLiteral("3.3") + QByteArray(12, '\0') + encrypted;
    }
    QByteArray frame;
    makeFrame(command, requestPayload, &frame);

    QTcpSocket socket;
    socket.connectToHost(ip, kLocalPort);
    if (!socket.waitForConnected(timeoutMs)) {
        *error = QStringLiteral("Cannot connect to Tuya device at %1:%2: %3")
                     .arg(ip).arg(kLocalPort).arg(socket.errorString());
        return false;
    }
    if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(timeoutMs)) {
        *error = QStringLiteral("Could not send a local Tuya request: %1").arg(socket.errorString());
        return false;
    }
    QByteArray payload;
    quint32 responseCommand = 0;
    if (!readFrame(socket, &payload, &responseCommand, error, timeoutMs))
        return false;
    if (responseCommand == 0x09 || responseCommand == 0x0b) {
        *error = QStringLiteral("Tuya device rejected the local request (command %1)").arg(responseCommand);
        return false;
    }
    if (payload.isEmpty() && command == kControlCommand) {
        *response = {};
        return true;
    }
    QByteArray decoded = payload;
    if (payload.startsWith(QByteArrayLiteral("3.3")))
        decoded = payload.mid(15);
    QJsonParseError parseError;
    QByteArray plainCandidate = decoded;
    while (plainCandidate.endsWith('\0'))
        plainCandidate.chop(1);
    QJsonDocument document = QJsonDocument::fromJson(plainCandidate, &parseError);
    const bool appearsPlain = plainCandidate.trimmed().startsWith('{');
    if (!document.isObject() && !appearsPlain) {
        decoded = aesEcb(decoded, keyBytes, false);
        if (decoded.isEmpty()) {
            *error = QStringLiteral("Could not decrypt the local Tuya response; check the local key");
            return false;
        }
        while (decoded.endsWith('\0'))
            decoded.chop(1);
        document = QJsonDocument::fromJson(decoded, &parseError);
    }
    if (!document.isObject()) {
        *error = QStringLiteral("Tuya returned an unreadable local response (%1)").arg(parseError.errorString());
        return false;
    }
    *response = document.object();
    return true;
}

QJsonObject statusQuery(const QString &id)
{
    QJsonObject query;
    query.insert(QStringLiteral("gwId"), id);
    query.insert(QStringLiteral("devId"), id);
    query.insert(QStringLiteral("uid"), id);
    query.insert(QStringLiteral("t"), QString::number(QDateTime::currentSecsSinceEpoch()));
    return query;
}

QJsonObject datapointsFromResponse(const QJsonObject &response)
{
    QJsonObject result = response.value(QStringLiteral("dps")).toObject();
    if (!result.isEmpty())
        return result;
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    result = data.value(QStringLiteral("dps")).toObject();
    return result;
}

void runLocalRequest(const TuyaLocalClient::Device &device, quint32 command,
                     const QJsonObject &body,
                     std::function<void(bool, const QJsonObject &, const QString &)> callback)
{
    QJsonObject response;
    QString error;
    const bool ok = exchange(device.ip, device.key, device.version, command, body,
                             &response, &error);
    callback(ok, response, error);
}

QStringList localSubnetCandidates()
{
    QSet<QString> candidates;
    for (const QNetworkInterface &interface : QNetworkInterface::allInterfaces()) {
        if (!(interface.flags() & QNetworkInterface::IsUp)
            || !(interface.flags() & QNetworkInterface::IsRunning)
            || (interface.flags() & QNetworkInterface::IsLoopBack))
            continue;

        for (const QNetworkAddressEntry &entry : interface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                continue;

            bool valid = false;
            const quint32 local = entry.ip().toIPv4Address(&valid);
            if (!valid)
                continue;

            int prefix = entry.prefixLength();
            if (prefix < 0 || prefix > 32)
                prefix = 24;
            // Bound the probe to the current /24 even on large corporate or
            // mobile subnets. This keeps discovery quick and predictable.
            prefix = qMin(prefix, 24);
            const quint32 mask = prefix == 0 ? 0u : (0xffffffffu << (32 - prefix));
            const quint32 network = local & mask;
            const quint32 broadcast = network | ~mask;
            const quint32 localSegment = local & 0xffffff00u;
            const quint32 first = qMax(network + 1, localSegment + 1);
            const quint32 last = qMin(broadcast - 1, localSegment + 254);
            for (quint32 address = first; address <= last; ++address) {
                if (address == local)
                    continue;
                candidates.insert(QHostAddress(address).toString());
            }
        }
    }

    QStringList result = candidates.values();
    result.sort();
    return result;
}

bool responseBelongsToDevice(const QJsonObject &response, const QString &deviceId)
{
    QStringList returnedIds;
    for (const QString &field : {QStringLiteral("gwId"), QStringLiteral("devId"),
                                 QStringLiteral("id"), QStringLiteral("uid")}) {
        const QString value = response.value(field).toString();
        if (!value.isEmpty())
            returnedIds.append(value);
    }
    if (!returnedIds.isEmpty()) {
        for (const QString &id : returnedIds)
            if (id == deviceId)
                return true;
        return false;
    }

    // A successful encrypted response using the selected device's local key
    // is also a strong match when firmware omits its ID from status replies.
    return !datapointsFromResponse(response).isEmpty();
}
}

TuyaLocalClient::TuyaLocalClient(QObject *parent) : QObject(parent)
{
    discoveryPool_.setMaxThreadCount(24);
    discoveryPool_.setExpiryTimeout(1000);
    learningTimer_.setInterval(1800);
    connect(&learningTimer_, &QTimer::timeout, this, &TuyaLocalClient::pollLearning);
}

void TuyaLocalClient::discoverLocalIp(const QString &deviceId)
{
    if (!discoveringDeviceId_.isEmpty()) {
        emit localIpDiscoveryFinished(deviceId, false, {},
                                      QStringLiteral("Another Tuya LAN search is already running"));
        return;
    }

    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend()) {
        emit localIpDiscoveryFinished(deviceId, false, {}, QStringLiteral("Tuya device was not found in the saved list"));
        return;
    }
    const Device device = it.value();
    if (device.version != QStringLiteral("3.3") || device.key.toUtf8().size() != 16) {
        emit localIpDiscoveryFinished(deviceId, false, {},
                                      QStringLiteral("LAN discovery currently requires protocol 3.3 and a valid local key"));
        return;
    }

    const QStringList candidates = localSubnetCandidates();
    if (candidates.isEmpty()) {
        emit localIpDiscoveryFinished(deviceId, false, {},
                                      QStringLiteral("No active IPv4 LAN interface was found"));
        return;
    }

    discoveringDeviceId_ = deviceId;
    discoveryFound_ = false;
    discoveryRemaining_ = candidates.size();
    const int generation = ++discoveryGeneration_;
    discoveryCancelled_ = QSharedPointer<QAtomicInt>::create(0);
    const QSharedPointer<QAtomicInt> cancelled = discoveryCancelled_;
    emit localIpDiscoveryProgress(deviceId,
        QStringLiteral("Searching %1 local addresses…").arg(candidates.size()));

    QPointer<TuyaLocalClient> guard(this);
    for (const QString &ip : candidates) {
        discoveryPool_.start(QRunnable::create([guard, device, ip, deviceId, generation, cancelled]() {
            bool found = false;
            QJsonObject response;
            QString error;
            if (!cancelled->loadAcquire()) {
                const bool ok = exchange(ip, device.key, device.version, kDpQueryCommand,
                                         statusQuery(device.id), &response, &error, 350);
                found = ok && responseBelongsToDevice(response, device.id);
            }

            if (!guard)
                return;
            QMetaObject::invokeMethod(guard.data(), [guard, deviceId, generation, ip, found, cancelled]() {
                if (!guard || generation != guard->discoveryGeneration_)
                    return;
                if (found && !guard->discoveryFound_) {
                    guard->discoveryFound_ = true;
                    cancelled->storeRelease(1);
                    if (guard->devices_.contains(deviceId))
                        guard->devices_[deviceId].ip = ip;
                    emit guard->localIpDiscoveryFinished(deviceId, true, ip,
                                                         QStringLiteral("Device found on the local network"));
                }
                if (--guard->discoveryRemaining_ == 0) {
                    if (!guard->discoveryFound_)
                        emit guard->localIpDiscoveryFinished(deviceId, false, {},
                            QStringLiteral("No matching device found. Check Wi-Fi, protocol 3.3, and local port 6668."));
                    guard->discoveringDeviceId_.clear();
                }
            }, Qt::QueuedConnection);
        }));
    }
}

void TuyaLocalClient::setDevicesJson(const QString &json)
{
    devices_.clear();
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray())
        return;
    for (const QJsonValue &value : document.array()) {
        const QJsonObject entry = value.toObject();
        const QJsonObject raw = entry.value(QStringLiteral("raw")).toObject();
        const QJsonObject specs = raw.value(QStringLiteral("specifications")).toObject();
        Device device;
        device.id = entry.value(QStringLiteral("id")).toString();
        device.name = entry.value(QStringLiteral("name")).toString();
        device.ip = entry.value(QStringLiteral("ip")).toString();
        device.key = entry.value(QStringLiteral("key")).toString();
        device.version = jsonString(entry.value(QStringLiteral("version")));
        if (device.version.isEmpty()) device.version = jsonString(raw.value(QStringLiteral("version")));
        if (device.version.isEmpty()) device.version = jsonString(raw.value(QStringLiteral("protocolVersion")));
        if (device.version.isEmpty()) device.version = jsonString(raw.value(QStringLiteral("protocol_version")));
        if (device.version.isEmpty()) device.version = jsonString(raw.value(QStringLiteral("ver")));
        device.functions = specs.value(QStringLiteral("functions")).toArray();
        device.statuses = specs.value(QStringLiteral("status")).toArray();
        if (device.statuses.isEmpty()) device.statuses = specs.value(QStringLiteral("statuses")).toArray();
        if (!device.id.isEmpty())
            devices_.insert(device.id, device);
    }
}

QString TuyaLocalClient::datapointsJson(const QString &deviceId) const
{
    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend())
        return QStringLiteral("[]");
    QJsonArray points;
    QSet<QString> seen;
    const auto append = [&points, &seen](const QJsonArray &source, const QString &kind) {
        for (const QJsonValue &value : source) {
            const QJsonObject point = value.toObject();
            const QString code = point.value(QStringLiteral("code")).toString();
            if (code.isEmpty() || seen.contains(code))
                continue;
            seen.insert(code);
            QJsonObject entry;
            entry.insert(QStringLiteral("code"), code);
            entry.insert(QStringLiteral("name"), point.value(QStringLiteral("name")).toString());
            entry.insert(QStringLiteral("kind"), kind);
            points.append(entry);
        }
    };
    append(it->functions, QStringLiteral("function"));
    append(it->statuses, QStringLiteral("status"));
    return QString::fromUtf8(QJsonDocument(points).toJson(QJsonDocument::Compact));
}

void TuyaLocalClient::sendDatapoint(const QString &deviceId, const QString &code,
                                    const QVariant &value)
{
    QJsonObject datapoints;
    datapoints.insert(code, QJsonValue::fromVariant(value));
    sendDatapoints(deviceId, datapoints);
}

void TuyaLocalClient::sendDatapoints(const QString &deviceId, const QJsonObject &datapoints)
{
    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend() || datapoints.isEmpty()) {
        emit commandFinished(deviceId, false, QStringLiteral("Tuya device or datapoint is not configured"), 0);
        return;
    }
    for (auto dp = datapoints.constBegin(); dp != datapoints.constEnd(); ++dp) {
        bool supported = false;
        for (const QJsonValue &point : it->functions) {
            if (point.toObject().value(QStringLiteral("code")).toString() == dp.key()) {
                supported = true;
                break;
            }
        }
        if (!supported) {
            emit commandFinished(deviceId, false,
                                 QStringLiteral("Datapoint %1 is not listed as a writable function").arg(dp.key()), 0);
            return;
        }
    }
    if (it->ip.trimmed().isEmpty()) {
        emit commandFinished(deviceId, false, QStringLiteral("No LAN IP is stored for this Tuya device"), 0);
        return;
    }
    QJsonObject body;
    body.insert(QStringLiteral("devId"), deviceId);
    body.insert(QStringLiteral("uid"), deviceId);
    body.insert(QStringLiteral("t"), QString::number(QDateTime::currentSecsSinceEpoch()));
    body.insert(QStringLiteral("dps"), datapoints);
    const Device device = *it;
    QPointer<TuyaLocalClient> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, device, body, deviceId] {
        runLocalRequest(device, kControlCommand, body,
            [guard, deviceId](bool ok, const QJsonObject &, const QString &error) {
                if (!guard) return;
                QMetaObject::invokeMethod(guard, [guard, deviceId, ok, error] {
                    if (guard)
                        emit guard->commandFinished(deviceId, ok,
                            ok ? QStringLiteral("Local command sent") : error, ok ? 0 : -1);
                }, Qt::QueuedConnection);
            });
    }));
}

void TuyaLocalClient::startDatapointLearning(const QString &deviceId)
{
    stopDatapointLearning();
    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend() || it->ip.trimmed().isEmpty()) {
        emit errorOccurred(QStringLiteral("Select a Tuya device with a saved LAN IP first"), 0);
        return;
    }
    if (it->version != QStringLiteral("3.3")) {
        emit errorOccurred(QStringLiteral("Local learning currently supports Tuya protocol 3.3; this device reports %1")
                               .arg(it->version.isEmpty() ? QStringLiteral("unknown version") : it->version), 0);
        return;
    }
    learningDeviceId_ = deviceId;
    learningBaseline_ = {};
    learningTimer_.start();
    pollLearning();
}

void TuyaLocalClient::stopDatapointLearning()
{
    learningTimer_.stop();
    learningDeviceId_.clear();
    learningBaseline_ = {};
}

void TuyaLocalClient::pollLearning()
{
    if (learningInFlight_ || learningDeviceId_.isEmpty())
        return;
    const auto it = devices_.constFind(learningDeviceId_);
    if (it == devices_.cend()) {
        stopDatapointLearning();
        return;
    }
    learningInFlight_ = true;
    const Device device = *it;
    const QString deviceId = learningDeviceId_;
    QPointer<TuyaLocalClient> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, device, deviceId] {
        QJsonObject response;
        QString error;
        const bool ok = exchange(device.ip, device.key, device.version, kDpQueryCommand,
                                 statusQuery(deviceId), &response, &error);
        const QJsonObject status = datapointsFromResponse(response);
        if (!guard) return;
        QMetaObject::invokeMethod(guard, [guard, deviceId, ok, status, error] {
            if (!guard) return;
            guard->learningInFlight_ = false;
            if (guard->learningDeviceId_ != deviceId) return;
            if (!ok) {
                guard->learningTimer_.stop();
                emit guard->errorOccurred(error, -1);
                return;
            }
            if (guard->learningBaseline_.isEmpty()) {
                guard->learningBaseline_ = status;
                return;
            }
            const auto deviceIt = guard->devices_.constFind(deviceId);
            if (deviceIt == guard->devices_.cend()) return;
            for (const QJsonValue &point : deviceIt->statuses) {
                const QString code = point.toObject().value(QStringLiteral("code")).toString();
                if (code.isEmpty() || !status.contains(code)) continue;
                if (guard->learningBaseline_.contains(code)
                    && guard->learningBaseline_.value(code) != status.value(code)) {
                    guard->stopDatapointLearning();
                    emit guard->datapointLearned(deviceId, code, status.value(code));
                    return;
                }
            }
            guard->learningBaseline_ = status;
        }, Qt::QueuedConnection);
    }));
}
