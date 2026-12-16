#include "TuyaLocalClient.h"

#include <QDateTime>
#include <QCryptographicHash>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMetaObject>
#include <QNetworkAddressEntry>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QMutexLocker>
#include <QPointer>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <QThread>
#include <QTcpSocket>
#include <QTimer>

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

namespace {
constexpr quint32 kFrameStart = 0x000055aa;
constexpr quint32 kFrameEnd = 0x0000aa55;
constexpr quint32 kDpQueryCommand = 0x0a;
constexpr quint32 kControlCommand = 0x07;
constexpr int kLocalPort = 6668;
constexpr quint32 kFrameStart6699 = 0x00006699;
constexpr int kUdpPlainPort = 6666;
constexpr int kUdpEncryptedPort = 6667;
constexpr int kUdpAppPort = 7000;

// Tuya devices announce their state changes as UDP broadcasts encrypted with
// this well-known key, which is shared by every Tuya app build.
QByteArray udpKey()
{
    static const QByteArray key = QCryptographicHash::hash(
        QByteArrayLiteral("yGAdlopoPVldABfn"), QCryptographicHash::Md5);
    return key;
}

// Enable detailed Tuya LAN diagnostics only when explicitly requested.
void tuyaLog(const QString &message)
{
    static const bool enabled = qEnvironmentVariable("FEYZI_TUYA_DEBUG").trimmed()
        == QStringLiteral("1");
    if (enabled)
        qDebug().noquote() << "[Tuya]" << message;
}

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

QByteArray aesEcbNoPadding(const QByteArray &input, const QByteArray &key, bool encrypt)
{
    if (key.size() != 16 || input.size() % 16 != 0)
        return {};
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    QByteArray output(input.size() + EVP_MAX_BLOCK_LENGTH, '\0');
    int first = 0, last = 0;
    const bool ok = (encrypt
        ? EVP_EncryptInit_ex(ctx, EVP_aes_128_ecb(), nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()), nullptr)
        : EVP_DecryptInit_ex(ctx, EVP_aes_128_ecb(), nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()), nullptr)) == 1
        && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1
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

QByteArray trimTrailingNuls(QByteArray data);
bool makeFrame(quint32 command, const QByteArray &payload, QByteArray *frame);

QByteArray hmacSha256(const QByteArray &data, const QByteArray &key)
{
    QByteArray result(EVP_MAX_MD_SIZE, '\0');
    unsigned int size = 0;
    if (!HMAC(EVP_sha256(), key.constData(), key.size(),
              reinterpret_cast<const unsigned char *>(data.constData()), data.size(),
              reinterpret_cast<unsigned char *>(result.data()), &size))
        return {};
    result.resize(int(size));
    return result;
}

bool readRawFrame(QTcpSocket &socket, QByteArray *bytes, QString *error, int timeoutMs)
{
    bytes->clear();
    while (bytes->size() < 16) {
        if (!socket.waitForReadyRead(timeoutMs) && socket.bytesAvailable() == 0) {
            *error = QStringLiteral("No response from Tuya device on local port 6668");
            return false;
        }
        *bytes += socket.readAll();
    }
    if (readU32(bytes->constData()) != kFrameStart) {
        *error = QStringLiteral("Invalid Tuya LAN frame header");
        return false;
    }
    const quint32 length = readU32(bytes->constData() + 12);
    if (length < 8 || length > 1024 * 1024) {
        *error = QStringLiteral("Invalid Tuya LAN frame length");
        return false;
    }
    const qsizetype total = 16 + qsizetype(length);
    while (bytes->size() < total) {
        if (!socket.waitForReadyRead(timeoutMs) && socket.bytesAvailable() == 0) {
            *error = QStringLiteral("Incomplete response from Tuya device");
            return false;
        }
        *bytes += socket.readAll();
    }
    bytes->truncate(total);
    return true;
}

bool writeFrame(QTcpSocket &socket, const QByteArray &frame, QString *error, int timeoutMs)
{
    if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(timeoutMs)) {
        *error = QStringLiteral("Could not send a local Tuya request: %1").arg(socket.errorString());
        return false;
    }
    return true;
}

bool exchange34(QTcpSocket &socket, const QByteArray &localKey, quint32 command,
                const QJsonObject &body, QJsonObject *response, QString *error,
                int timeoutMs)
{
    // Tuya 3.4 establishes a fresh session for every TCP connection.
    QByteArray clientNonce(16, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char *>(clientNonce.data()), clientNonce.size()) != 1) {
        *error = QStringLiteral("Could not create Tuya session nonce");
        return false;
    }
    const auto makeAuthenticatedFrame = [](quint32 seq, quint32 cmd, const QByteArray &payload,
                                           const QByteArray &macKey) {
        QByteArray out;
        appendU32(out, kFrameStart);
        appendU32(out, seq);
        appendU32(out, cmd);
        appendU32(out, quint32(payload.size() + 36));
        out += payload;
        out += hmacSha256(out, macKey);
        appendU32(out, kFrameEnd);
        return out;
    };
    // The 3.4 negotiation payloads use AES-ECB with PKCS#7 padding, including
    // the 16-byte client nonce and the 32-byte finish HMAC.
    const QByteArray encryptedNonce = aesEcb(clientNonce, localKey, true);
    const QByteArray startFrame = makeAuthenticatedFrame(1, 0x03, encryptedNonce, localKey);
    if (encryptedNonce.isEmpty() || !writeFrame(socket, startFrame, error, timeoutMs))
        return false;

    QByteArray frame;
    if (!readRawFrame(socket, &frame, error, timeoutMs))
        return false;
    const int handshakeMacOffset = frame.size() - 36;
    if (frame.size() < 16 + 4 + 48 + 36) {
        *error = QStringLiteral("Tuya 3.4 session response is too short (%1 bytes)").arg(frame.size());
        return false;
    }
    if (readU32(frame.constData() + 8) != 0x04) {
        *error = QStringLiteral("Tuya 3.4 expected session response command 0x04, received 0x%1")
                     .arg(QString::number(readU32(frame.constData() + 8), 16));
        return false;
    }
    if (readU32(frame.constData() + frame.size() - 4) != kFrameEnd) {
        *error = QStringLiteral("Tuya 3.4 session response has an invalid frame suffix");
        return false;
    }
    if (hmacSha256(frame.left(handshakeMacOffset), localKey) != frame.mid(handshakeMacOffset, 32)) {
        *error = QStringLiteral("Tuya 3.4 session response HMAC check failed");
        return false;
    }
    const QByteArray remoteBlock = aesEcb(frame.mid(20, handshakeMacOffset - 20), localKey, false);
    if (remoteBlock.size() < 48) {
        *error = QStringLiteral("Could not decrypt Tuya 3.4 session nonce");
        return false;
    }
    const QByteArray remoteNonce = remoteBlock.left(16);
    if (remoteBlock.mid(16, 32) != hmacSha256(clientNonce, localKey)) {
        *error = QStringLiteral("Tuya 3.4 session nonce authentication failed");
        return false;
    }
    QByteArray nonceXor(16, '\0');
    for (int i = 0; i < 16; ++i)
        nonceXor[i] = char(quint8(clientNonce[i]) ^ quint8(remoteNonce[i]));
    const QByteArray sessionKey = aesEcbNoPadding(nonceXor, localKey, true);
    const QByteArray finishPayload = aesEcb(hmacSha256(remoteNonce, localKey), localKey, true);
    const QByteArray finishFrame = makeAuthenticatedFrame(readU32(frame.constData() + 4) + 1,
                                                           0x05, finishPayload, localKey);
    if (sessionKey.size() != 16 || !writeFrame(socket, finishFrame, error, timeoutMs))
        return false;

    const quint32 wireCommand = command == kDpQueryCommand ? 0x10
        : command == kControlCommand ? 0x0d : command;
    QJsonObject wireBody = body;
    if (command == kDpQueryCommand)
        wireBody = {};
    if (command == kControlCommand) {
        wireBody = {{QStringLiteral("protocol"), 5},
                    {QStringLiteral("t"), QDateTime::currentSecsSinceEpoch()},
                    {QStringLiteral("data"), body}};
    }
    QByteArray plain = QJsonDocument(wireBody).toJson(QJsonDocument::Compact);
    if (wireCommand != 0x10)
        plain.prepend(QByteArrayLiteral("3.4") + QByteArray(12, '\0'));
    const QByteArray requestPayload = aesEcb(plain, sessionKey, true);
    const QByteArray requestFrame = makeAuthenticatedFrame(readU32(frame.constData() + 4) + 2,
                                                            wireCommand, requestPayload, sessionKey);
    if (!writeFrame(socket, requestFrame, error, timeoutMs))
        return false;

    if (!readRawFrame(socket, &frame, error, timeoutMs))
        return false;
    if (frame.size() < 16 + 4 + 32 + 4 || readU32(frame.constData() + frame.size() - 4) != kFrameEnd) {
        *error = QStringLiteral("Invalid Tuya 3.4 response frame");
        return false;
    }
    const int macOffset = frame.size() - 36;
    const QByteArray expectedMac = hmacSha256(frame.left(macOffset), sessionKey);
    if (expectedMac != frame.mid(macOffset, 32)) {
        *error = QStringLiteral("Tuya 3.4 response authentication failed");
        return false;
    }
    const quint32 responseCommand = readU32(frame.constData() + 8);
    if (responseCommand != 0x08 && responseCommand != 0x0a && responseCommand != 0x07
        && responseCommand != 0x10 && responseCommand != 0x0d) {
        *error = QStringLiteral("Unexpected Tuya response command %1").arg(responseCommand);
        return false;
    }
    if (readU32(frame.constData() + 16) != 0) {
        *error = QStringLiteral("Tuya device returned local error %1").arg(readU32(frame.constData() + 16));
        return false;
    }
    const QByteArray responsePayload = frame.mid(20, macOffset - 20);
    if (responsePayload.isEmpty() && command == kControlCommand) {
        *response = {};
        return true;
    }
    QByteArray encryptedResponse = responsePayload;
    if (encryptedResponse.startsWith(QByteArrayLiteral("3.4")))
        encryptedResponse = encryptedResponse.mid(15);
    QByteArray decoded = aesEcb(encryptedResponse, sessionKey, false);
    decoded = trimTrailingNuls(decoded);
    const QJsonDocument json = QJsonDocument::fromJson(decoded);
    if (!json.isObject()) {
        *error = QStringLiteral("Could not decode Tuya 3.4 local response");
        return false;
    }
    *response = json.object();
    return true;
}

QByteArray aesGcmDecrypt(const QByteArray &input, const QByteArray &key,
                         const QByteArray &iv, const QByteArray &tag,
                         const QByteArray &aad)
{
    if (key.size() != 16 || iv.isEmpty() || tag.size() != 16 || input.isEmpty())
        return {};
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    QByteArray output(input.size() + EVP_MAX_BLOCK_LENGTH, '\0');
    int first = 0;
    int last = 0;
    int ignored = 0;
    QByteArray mutableTag = tag;
    const bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv.size(), nullptr) == 1
        && EVP_DecryptInit_ex(ctx, nullptr, nullptr,
                              reinterpret_cast<const unsigned char *>(key.constData()),
                              reinterpret_cast<const unsigned char *>(iv.constData())) == 1
        && (aad.isEmpty()
            || EVP_DecryptUpdate(ctx, nullptr, &ignored,
                                 reinterpret_cast<const unsigned char *>(aad.constData()),
                                 aad.size()) == 1)
        && EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(output.data()), &first,
                             reinterpret_cast<const unsigned char *>(input.constData()),
                             input.size()) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, mutableTag.size(),
                               mutableTag.data()) == 1
        && EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(output.data()) + first,
                               &last) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok)
        return {};
    output.resize(first + last);
    return output;
}

QByteArray trimTrailingNuls(QByteArray data)
{
    while (data.endsWith('\0'))
        data.chop(1);
    return data;
}

// Decodes the payload of a Tuya UDP broadcast. Devices use three wire formats:
// a 55AA frame (plain or AES-ECB encrypted), a 6699 frame (AES-GCM), or a bare
// AES-ECB encrypted JSON blob.
QByteArray decryptUdp(const QByteArray &datagram)
{
    const QByteArray key = udpKey();
    if (datagram.size() < 4)
        return {};
    const quint32 prefix = readU32(datagram.constData());
    if (prefix == kFrameStart) {
        // A UDP datagram always carries exactly one frame, so the payload is
        // taken from the datagram length. Firmware is inconsistent about the
        // length field, and this stays correct either way.
        const qsizetype total = datagram.size();
        if (total < 20 + 8 + 1)
            return {};
        const QByteArray payload = trimTrailingNuls(datagram.mid(20, total - 20 - 8));
        if (payload.startsWith('{'))
            return payload;
        return trimTrailingNuls(aesEcb(payload, key, false));
    }
    if (prefix == kFrameStart6699) {
        // 6699 header: prefix(4) + unknown(2) + sequence(4) + command(4) + length(4).
        constexpr qsizetype kHeader6699 = 18;
        const qsizetype total = datagram.size();
        // Trailer: 16-byte GCM tag followed by the 4-byte suffix.
        if (total < kHeader6699 + 12 + 16 + 4 + 1)
            return {};
        const QByteArray region = datagram.mid(kHeader6699, total - kHeader6699 - 20);
        const QByteArray iv = region.left(12);
        const QByteArray cipherText = region.mid(12);
        const QByteArray tag = datagram.mid(total - 20, 16);
        QByteArray plain = trimTrailingNuls(
            aesGcmDecrypt(cipherText, key, iv, tag, datagram.mid(4, kHeader6699 - 4)));
        if (plain.isEmpty())
            return {};
        // Some firmware prefixes the JSON with a 4-byte return code.
        if (!plain.startsWith('{') && plain.mid(4, 1) == "{")
            plain = plain.mid(4);
        return plain;
    }
    return trimTrailingNuls(aesEcb(datagram, key, false));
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
    // Firmware answers with STATUS (0x08), DP_QUERY (0x0a) or CONTROL (0x07)
    // depending on the model; all of them carry the datapoints payload.
    if (*responseCommand != 0x08 && *responseCommand != 0x0a && *responseCommand != 0x07) {
        *error = QStringLiteral("Unexpected Tuya response command %1").arg(*responseCommand);
        return false;
    }
    *payload = bytes.mid(20, qsizetype(length) - 12);
    return true;
}

bool exchange(const QString &ip, const QString &key, const QString &version,
              quint32 command, const QJsonObject &body, QJsonObject *response,
              QString *error, int timeoutMs = 1500)
{
    if (version != QStringLiteral("3.3") && version != QStringLiteral("3.4")) {
        *error = QStringLiteral("Local Tuya protocol %1 is not supported yet (protocols 3.3 and 3.4 are supported)").arg(version);
        return false;
    }
    const QByteArray keyBytes = key.toUtf8();
    if (keyBytes.size() != 16) {
        *error = QStringLiteral("The saved Tuya local key is missing or is not 16 bytes");
        return false;
    }
    if (version == QStringLiteral("3.4")) {
        QTcpSocket socket;
        socket.connectToHost(ip, kLocalPort);
        if (!socket.waitForConnected(timeoutMs)) {
            *error = QStringLiteral("Cannot connect to Tuya device at %1:%2: %3")
                         .arg(ip).arg(kLocalPort).arg(socket.errorString());
            return false;
        }
        return exchange34(socket, keyBytes, command, body, response, error, timeoutMs);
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
    // The device accepts a single local connection and briefly refuses new
    // ones right after the previous socket closes, so retry once.
    bool connected = socket.waitForConnected(timeoutMs);
    if (!connected) {
        socket.abort();
        QThread::msleep(400);
        socket.connectToHost(ip, kLocalPort);
        connected = socket.waitForConnected(timeoutMs);
    }
    if (!connected) {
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
    tuyaLog(QStringLiteral("TCP: response command 0x%1, %2 payload bytes")
                .arg(QString::number(responseCommand, 16)).arg(payload.size()));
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
        tuyaLog(QStringLiteral("TCP: unreadable payload %1")
                    .arg(QString::fromLatin1(plainCandidate.left(200).toHex(' '))));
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
    if (!result.isEmpty())
        return result;
    result = response.value(QStringLiteral("status")).toObject();
    if (!result.isEmpty())
        return result;
    result = data.value(QStringLiteral("status")).toObject();
    if (!result.isEmpty())
        return result;
    const QJsonArray statusArray = response.value(QStringLiteral("dps")).toArray();
    for (const QJsonValue &value : statusArray) {
        const QJsonObject point = value.toObject();
        const QJsonValue rawId = point.value(QStringLiteral("dpId"));
        const QString id = rawId.isDouble() ? QString::number(rawId.toInt()) : rawId.toString();
        if (!id.isEmpty() && point.contains(QStringLiteral("value")))
            result.insert(id, point.value(QStringLiteral("value")));
    }
    return result;
}

QString dpIdFromSpecification(const QJsonObject &point)
{
    for (const QString &field : {QStringLiteral("dpId"), QStringLiteral("dp_id"),
                                 QStringLiteral("dpID"), QStringLiteral("id")}) {
        const QJsonValue value = point.value(field);
        const QString candidate = value.isString() ? value.toString()
                                                    : value.isDouble() ? QString::number(value.toInt()) : QString();
        bool numeric = false;
        candidate.toUInt(&numeric);
        if (numeric)
            return candidate;
    }
    const QString code = point.value(QStringLiteral("code")).toString();
    bool numeric = false;
    code.toUInt(&numeric);
    return numeric ? code : QString();
}

bool sameDatapointValue(const QJsonValue &actual, const QJsonValue &requested)
{
    if (actual == requested)
        return true;
    if (requested.isBool()) {
        const QString text = actual.toVariant().toString().toLower();
        return text == (requested.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
            || text == (requested.toBool() ? QStringLiteral("1") : QStringLiteral("0"));
    }
    if (requested.isDouble() && actual.isString()) {
        bool ok = false;
        const double value = actual.toString().toDouble(&ok);
        return ok && value == requested.toDouble();
    }
    return false;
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
    statusTimer_.setInterval(3000);
    connect(&statusTimer_, &QTimer::timeout, this, &TuyaLocalClient::pollStatuses);
    statusTimer_.start();
    autoDiscoverTimer_.setInterval(20000);
    connect(&autoDiscoverTimer_, &QTimer::timeout, this,
            &TuyaLocalClient::autoDiscoverMissingIps);
    autoDiscoverTimer_.start();
    startUdpListener();
}

void TuyaLocalClient::autoDiscoverMissingIps()
{
    if (!discoveringDeviceId_.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
        const Device &device = it.value();
        if (!device.ip.trimmed().isEmpty())
            continue;
        if ((!device.version.isEmpty() && device.version != QStringLiteral("3.3")
             && device.version != QStringLiteral("3.4"))
            || device.key.toUtf8().size() != 16)
            continue;
        // Give each device one search per minute instead of probing the whole
        // subnet on every timer tick.
        if (now - lastAutoDiscover_.value(it.key()) < 60000)
            continue;
        lastAutoDiscover_.insert(it.key(), now);
        tuyaLog(QStringLiteral("AUTO: searching the LAN for %1").arg(it.key()));
        discoverLocalIp(it.key());
        return;
    }
}

void TuyaLocalClient::startUdpListener()
{
    if (!udpSockets_.isEmpty())
        return;
    // Devices broadcast their state changes to 6666 (protocol 3.1), 6667
    // (protocol 3.3) and 7000 (Tuya app port). Listen on all of them; a port
    // that another process already owns exclusively is simply skipped.
    for (const int port : {kUdpPlainPort, kUdpEncryptedPort, kUdpAppPort}) {
        auto *socket = new QUdpSocket(this);
        if (!socket->bind(QHostAddress::AnyIPv4, quint16(port),
                          QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
            tuyaLog(QStringLiteral("UDP: cannot listen on port %1: %2")
                        .arg(port).arg(socket->errorString()));
            delete socket;
            continue;
        }
        tuyaLog(QStringLiteral("UDP: listening on port %1").arg(port));
        connect(socket, &QUdpSocket::readyRead, this, &TuyaLocalClient::onUdpReadyRead);
        udpSockets_.append(socket);
    }
}

void TuyaLocalClient::onUdpReadyRead()
{
    auto *socket = qobject_cast<QUdpSocket *>(sender());
    if (!socket)
        return;
    while (socket->hasPendingDatagrams()) {
        const QNetworkDatagram datagram = socket->receiveDatagram();
        if (!datagram.isValid() || datagram.data().isEmpty())
            continue;
        handleBroadcast(datagram.data(), datagram.senderAddress(), socket->localPort());
    }
}

void TuyaLocalClient::handleBroadcast(const QByteArray &datagram, const QHostAddress &sender,
                                      quint16 localPort)
{
    tuyaLog(QStringLiteral("UDP: %1 bytes from %2 on port %3")
                .arg(datagram.size())
                .arg(sender.toString())
                .arg(localPort));
    const QByteArray plain = decryptUdp(datagram);
    if (plain.isEmpty() || !plain.startsWith('{')) {
        const QString prefix = datagram.size() >= 4
            ? QString::number(readU32(datagram.constData()), 16)
            : QStringLiteral("short");
        tuyaLog(QStringLiteral("UDP: decrypt FAILED (prefix 0x%1, %2 bytes)")
                    .arg(prefix, QString::number(datagram.size())));
        return;
    }
    tuyaLog(QStringLiteral("UDP: payload %1").arg(QString::fromUtf8(plain.left(500))));
    const QJsonDocument document = QJsonDocument::fromJson(plain);
    if (!document.isObject()) {
        tuyaLog(QStringLiteral("UDP: payload is not a JSON object"));
        return;
    }
    const QJsonObject payload = document.object();
    if (payload.value(QStringLiteral("from")).toString() == QStringLiteral("app")) {
        tuyaLog(QStringLiteral("UDP: ignored, broadcast came from an app"));
        return;
    }
    QString deviceId = payload.value(QStringLiteral("gwId")).toString();
    if (deviceId.isEmpty())
        deviceId = payload.value(QStringLiteral("devId")).toString();
    if (deviceId.isEmpty())
        deviceId = payload.value(QStringLiteral("id")).toString();
    const QString announcedId = deviceId;
    if (!devices_.contains(deviceId)) {
        // Firmware that omits its ID is matched by the sender address instead.
        const QString senderIp = sender.toString();
        deviceId.clear();
        for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
            if (!it->ip.trimmed().isEmpty() && it->ip == senderIp) {
                deviceId = it.key();
                break;
            }
        }
    }
    if (deviceId.isEmpty() || !devices_.contains(deviceId)) {
        tuyaLog(QStringLiteral("UDP: no saved device matches id '%1' or address %2 (saved: %3)")
                    .arg(announcedId, sender.toString(), devices_.keys().join(QStringLiteral(", "))));
        return;
    }
    tuyaLog(QStringLiteral("UDP: matched saved device %1").arg(deviceId));
    const QString announcedVersion = payload.value(QStringLiteral("version")).toString(
        payload.value(QStringLiteral("pv")).toString());
    const QString discoveredIp = sender.protocol() == QAbstractSocket::IPv4Protocol
        ? sender.toString() : payload.value(QStringLiteral("ip")).toString();
    const QString usableVersion = announcedVersion == QStringLiteral("3.3")
            || announcedVersion == QStringLiteral("3.4")
        ? announcedVersion : devices_[deviceId].version;
    if (!discoveredIp.isEmpty()
        && (devices_[deviceId].ip != discoveredIp || devices_[deviceId].version != usableVersion)) {
        devices_[deviceId].ip = discoveredIp;
        if (!usableVersion.isEmpty())
            devices_[deviceId].version = usableVersion;
        tuyaLog(QStringLiteral("UDP: discovered %1 at %2 using local protocol %3")
                    .arg(deviceId, discoveredIp, usableVersion));
        emit localDeviceDiscovered(deviceId, discoveredIp, usableVersion);
        if (discoveringDeviceId_ == deviceId) {
            ++discoveryGeneration_;
            discoveryCancelled_->storeRelease(1);
            discoveringDeviceId_.clear();
            emit localIpDiscoveryFinished(deviceId, true, discoveredIp, usableVersion,
                                           QStringLiteral("Device found from its LAN announcement"));
        }
    }

    const QJsonObject status = datapointsFromResponse(payload);
    if (status.isEmpty()) {
        tuyaLog(QStringLiteral("UDP: no dps in payload, asking %1 for its status").arg(deviceId));
        // A physical key press makes the device announce itself without its
        // datapoints. Ask the device for its current state right away instead
        // of waiting for the next polling cycle.
        requestStatus(deviceId);
        // The announcement can arrive before the device applies the change,
        // so confirm once more shortly after.
        QPointer<TuyaLocalClient> guard(this);
        QTimer::singleShot(900, this, [guard, deviceId] {
            if (guard)
                guard->requestStatus(deviceId);
        });
        return;
    }
    publishStatus(deviceId, status);
}

void TuyaLocalClient::publishStatus(const QString &deviceId, const QJsonObject &status)
{
    if (status.isEmpty())
        return;
    QJsonObject merged = latestStatuses_.value(deviceId);
    bool changed = false;
    const auto apply = [&merged, &changed](const QJsonObject &source) {
        for (auto dp = source.constBegin(); dp != source.constEnd(); ++dp) {
            if (merged.value(dp.key()) != dp.value())
                changed = true;
            merged.insert(dp.key(), dp.value());
        }
    };
    apply(status);

    const auto it = devices_.constFind(deviceId);
    if (it != devices_.cend()) {
        // Device status reports numeric DP IDs while bindings store the cloud
        // "code". Publish both keys so either lookup finds the value.
        QJsonObject aliases;
        for (const QJsonArray *source : {&it->statuses, &it->functions}) {
            for (const QJsonValue &value : *source) {
                const QJsonObject point = value.toObject();
                const QString code = point.value(QStringLiteral("code")).toString();
                const QString dpId = dpIdFromSpecification(point);
                if (code.isEmpty() || dpId.isEmpty() || code == dpId)
                    continue;
                if (merged.contains(dpId) && !merged.contains(code))
                    aliases.insert(code, merged.value(dpId));
            }
        }
        apply(aliases);
    }

    latestStatuses_.insert(deviceId, merged);
    if (changed) {
        tuyaLog(QStringLiteral("STATUS: %1 -> %2")
                    .arg(deviceId,
                         QString::fromUtf8(QJsonDocument(merged).toJson(QJsonDocument::Compact))));
        emit datapointsUpdated(deviceId,
            QString::fromUtf8(QJsonDocument(merged).toJson(QJsonDocument::Compact)));
    }
}

void TuyaLocalClient::discoverLocalIp(const QString &deviceId)
{
    if (!discoveringDeviceId_.isEmpty()) {
        emit localIpDiscoveryFinished(deviceId, false, {}, {},
                                      QStringLiteral("Another Tuya LAN search is already running"));
        return;
    }

    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend()) {
        emit localIpDiscoveryFinished(deviceId, false, {}, {}, QStringLiteral("Tuya device was not found in the saved list"));
        return;
    }
    Device device = it.value();
    // A freshly imported device has no protocol version; retain 3.3 as the
    // active probe fallback until its LAN announcement identifies it.
    if (device.version.isEmpty())
        device.version = QStringLiteral("3.3");
    if ((device.version != QStringLiteral("3.3") && device.version != QStringLiteral("3.4"))
        || device.key.toUtf8().size() != 16) {
        emit localIpDiscoveryFinished(deviceId, false, {}, {},
                                      QStringLiteral("LAN discovery requires a supported protocol and valid local key"));
        return;
    }

    // If an address is already saved, validate that exact host first. A subnet
    // sweep here can start hundreds of needless 3.4 handshakes and contend with
    // normal status polling to the same device.
    const QStringList candidates = device.ip.trimmed().isEmpty()
        ? localSubnetCandidates() : QStringList{device.ip.trimmed()};
    if (candidates.isEmpty()) {
        emit localIpDiscoveryFinished(deviceId, false, {}, {},
                                      QStringLiteral("No active IPv4 LAN interface was found"));
        return;
    }

    discoveringDeviceId_ = deviceId;
    discoverySavedIpError_.clear();
    discoveryFound_ = false;
    discoveryRemaining_ = candidates.size();
    const int generation = ++discoveryGeneration_;
    discoveryCancelled_ = QSharedPointer<QAtomicInt>::create(0);
    const QSharedPointer<QAtomicInt> cancelled = discoveryCancelled_;
    emit localIpDiscoveryProgress(deviceId,
        QStringLiteral("Searching %1 local addresses…").arg(candidates.size()));
    tuyaLog(QStringLiteral("DISCOVERY: searching for %1 (%2), saved IP %3, protocol %4, %5 IPv4 candidates")
                .arg(device.name, device.id, device.ip.isEmpty() ? QStringLiteral("none") : device.ip,
                     device.version, QString::number(candidates.size())));

    QPointer<TuyaLocalClient> guard(this);
    for (const QString &ip : candidates) {
        discoveryPool_.start(QRunnable::create([guard, device, ip, deviceId, generation, cancelled]() {
            bool found = false;
            QJsonObject response;
            QString error;
            if (!cancelled->loadAcquire()) {
                bool ok = false;
                if (ip == device.ip && !device.ip.isEmpty()) {
                    QMutexLocker requestLock(device.requestMutex.data());
                    ok = exchange(ip, device.key, device.version, kDpQueryCommand,
                                  statusQuery(device.id), &response, &error, 1500);
                } else {
                    ok = exchange(ip, device.key, device.version, kDpQueryCommand,
                                  statusQuery(device.id), &response, &error, 350);
                }
                found = ok && responseBelongsToDevice(response, device.id);
                if (ip == device.ip) {
                    tuyaLog(QStringLiteral("DISCOVERY: saved IP %1 probe: %2")
                                .arg(ip, found ? QStringLiteral("matched device")
                                               : ok ? QStringLiteral("device responded but ID/datapoints did not match")
                                                    : error));
                }
            }

            if (!guard)
                return;
            QMetaObject::invokeMethod(guard.data(), [guard, deviceId, generation, ip, found, cancelled,
                                                      version = device.version,
                                                      savedIp = device.ip, error]() {
                if (!guard || generation != guard->discoveryGeneration_)
                    return;
                if (!found && !savedIp.isEmpty() && ip == savedIp)
                    guard->discoverySavedIpError_ = error;
                if (found && !guard->discoveryFound_) {
                    guard->discoveryFound_ = true;
                    cancelled->storeRelease(1);
                    if (guard->devices_.contains(deviceId))
                        guard->devices_[deviceId].ip = ip;
                    emit guard->localIpDiscoveryFinished(deviceId, true, ip, version,
                                                         QStringLiteral("Device found on the local network"));
                }
                if (--guard->discoveryRemaining_ == 0) {
                    if (!guard->discoveryFound_)
                        emit guard->localIpDiscoveryFinished(deviceId, false, {}, {},
                            savedIp.trimmed().isEmpty()
                                ? QStringLiteral("No matching device found on the local network")
                                : QStringLiteral("No matching Tuya response at %1: %2")
                                      .arg(savedIp, guard->discoverySavedIpError_.isEmpty()
                                          ? QStringLiteral("check the local key, protocol version, and port 6668")
                                          : guard->discoverySavedIpError_));
                    guard->discoveringDeviceId_.clear();
                }
            }, Qt::QueuedConnection);
        }));
    }
}

void TuyaLocalClient::setDevicesJson(const QString &json)
{
    devices_.clear();
    latestStatuses_.clear();
    lastStatusRequest_.clear();
    statusRetryAfter_.clear();
    statusInFlight_.clear();
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray())
        return;
    for (const QJsonValue &value : document.array()) {
        const QJsonObject entry = value.toObject();
        const QJsonObject raw = entry.value(QStringLiteral("raw")).toObject();
        const QJsonObject specs = raw.value(QStringLiteral("specifications")).toObject();
        Device device;
        device.requestMutex = QSharedPointer<QMutex>::create();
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
    QStringList summary;
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
        summary.append(QStringLiteral("%1 @ %2 (v%3)")
                           .arg(it.key(),
                                it->ip.trimmed().isEmpty() ? QStringLiteral("no ip") : it->ip,
                                it->version));
    }
    tuyaLog(QStringLiteral("CONFIG: %1 device(s) loaded: %2")
                .arg(devices_.size())
                .arg(summary.join(QStringLiteral("; "))));
    QTimer::singleShot(0, this, &TuyaLocalClient::autoDiscoverMissingIps);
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
            const QString dpId = dpIdFromSpecification(point);
            const QString identity = kind + QLatin1Char(':') + (dpId.isEmpty() ? code : dpId);
            if (code.isEmpty() || seen.contains(identity))
                continue;
            seen.insert(identity);
            QJsonObject entry;
            entry.insert(QStringLiteral("code"), code);
            entry.insert(QStringLiteral("dpId"), dpId);
            entry.insert(QStringLiteral("name"), point.value(QStringLiteral("name")).toString());
            entry.insert(QStringLiteral("kind"), kind);
            points.append(entry);
        }
    };
    append(it->functions, QStringLiteral("function"));
    append(it->statuses, QStringLiteral("status"));
    const QJsonObject current = latestStatuses_.value(deviceId);
    for (auto dp = current.constBegin(); dp != current.constEnd(); ++dp) {
        bool numeric = false;
        dp.key().toUInt(&numeric);
        if (!numeric)
            continue;
        const QString identity = QStringLiteral("status:") + dp.key();
        if (seen.contains(identity))
            continue;
        seen.insert(identity);
        QJsonObject entry;
        entry.insert(QStringLiteral("code"), dp.key());
        entry.insert(QStringLiteral("dpId"), dp.key());
        entry.insert(QStringLiteral("name"), QStringLiteral("DP %1 (%2)").arg(dp.key(), dp.value().toVariant().toString()));
        entry.insert(QStringLiteral("kind"), QStringLiteral("status"));
        points.append(entry);
    }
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
    QJsonObject wireDatapoints;
    for (auto dp = datapoints.constBegin(); dp != datapoints.constEnd(); ++dp) {
        QString wireId;
        for (const QJsonValue &point : it->functions) {
            const QJsonObject function = point.toObject();
            const QString specId = dpIdFromSpecification(function);
            if (function.value(QStringLiteral("code")).toString() == dp.key()
                || (!specId.isEmpty() && specId == dp.key())) {
                wireId = specId;
                break;
            }
        }
        bool numericInput = false;
        dp.key().toUInt(&numericInput);
        // A binding may target a numeric DP ID directly when the cloud
        // specification exposes no mapping. The device is the source of truth:
        // send the DP and let the read-back below confirm what changed.
        if (wireId.isEmpty() && numericInput)
            wireId = dp.key();
        if (wireId.isEmpty()) {
            emit commandFinished(deviceId, false,
                QStringLiteral("Datapoint %1 has no numeric Tuya DP ID. Use Auto detect while toggling the physical control, then save the learned DP ID.").arg(dp.key()), 0);
            return;
        }
        wireDatapoints.insert(wireId, dp.value());
    }
    if (it->ip.trimmed().isEmpty()) {
        emit commandFinished(deviceId, false, QStringLiteral("No LAN IP is stored for this Tuya device"), 0);
        return;
    }
    QJsonObject body;
    body.insert(QStringLiteral("devId"), deviceId);
    body.insert(QStringLiteral("uid"), deviceId);
    body.insert(QStringLiteral("t"), QString::number(QDateTime::currentSecsSinceEpoch()));
    body.insert(QStringLiteral("dps"), wireDatapoints);
    const Device device = *it;
    QPointer<TuyaLocalClient> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, device, body, deviceId, wireDatapoints] {
        QMutexLocker requestLock(device.requestMutex.data());
        QJsonObject response;
        QString error;
        bool ok = exchange(device.ip, device.key, device.version, kControlCommand,
                           body, &response, &error);
        QString message = ok ? QStringLiteral("Tuya accepted the local command") : error;
        QJsonObject verifiedStatus;
        if (ok) {
            QThread::msleep(350);
            QJsonObject statusResponse;
            QString statusError;
            const bool statusOk = exchange(device.ip, device.key, device.version, kDpQueryCommand,
                                           statusQuery(deviceId), &statusResponse, &statusError);
            const QJsonObject status = datapointsFromResponse(statusResponse);
            if (statusOk && !status.isEmpty()) {
                verifiedStatus = status;
                bool allReported = true;
                for (auto dp = wireDatapoints.constBegin(); dp != wireDatapoints.constEnd(); ++dp) {
                    if (!status.contains(dp.key())) {
                        allReported = false;
                        continue;
                    }
                    if (!sameDatapointValue(status.value(dp.key()), dp.value())) {
                        ok = false;
                        message = QStringLiteral("Tuya acknowledged the command, but DP %1 still reports %2")
                                      .arg(dp.key(), status.value(dp.key()).toVariant().toString());
                        break;
                    }
                }
                if (ok && allReported)
                    message = "";//QStringLiteral("Local command verified by device status");
                else if (ok)
                    message = QStringLiteral("Tuya acknowledged the command, but the status reply omitted the requested DP");
            } else {
                message = QStringLiteral("Tuya acknowledged the command; status read-back was unavailable: %1")
                              .arg(statusError);
            }
        }
        if (!guard) return;
        QMetaObject::invokeMethod(guard, [guard, deviceId, ok, message, verifiedStatus] {
            if (!guard) return;
            guard->publishStatus(deviceId, verifiedStatus);
            emit guard->commandFinished(deviceId, ok, message, ok ? 0 : -1);
        }, Qt::QueuedConnection);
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
    if (it->version != QStringLiteral("3.3") && it->version != QStringLiteral("3.4")) {
        emit errorOccurred(QStringLiteral("Local learning currently supports Tuya protocols 3.3 and 3.4; this device reports %1")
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

void TuyaLocalClient::pollStatuses()
{
    const QStringList ids = devices_.keys();
    for (const QString &deviceId : ids)
        requestStatus(deviceId);
}

void TuyaLocalClient::requestStatus(const QString &deviceId)
{
    const auto it = devices_.constFind(deviceId);
    if (it == devices_.cend())
        return;
    const Device device = it.value();
    if (device.ip.trimmed().isEmpty()) {
        tuyaLog(QStringLiteral("STATUS: %1 has no LAN IP yet").arg(deviceId));
        return;
    }
    if ((device.version != QStringLiteral("3.3") && device.version != QStringLiteral("3.4"))
        || device.id == learningDeviceId_
        || statusInFlight_.contains(device.id))
        return;
    // Devices repeat their announcement several times per key press; keep the
    // extra status queries from piling up.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now < statusRetryAfter_.value(device.id))
        return;
    if (now - lastStatusRequest_.value(device.id) < 400)
        return;
    lastStatusRequest_.insert(device.id, now);
    tuyaLog(QStringLiteral("STATUS: querying %1 at %2").arg(deviceId, device.ip));
    statusInFlight_.insert(device.id);
    QPointer<TuyaLocalClient> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, device, deviceId] {
        QMutexLocker requestLock(device.requestMutex.data());
        QJsonObject response;
        QString error;
        const bool ok = exchange(device.ip, device.key, device.version, kDpQueryCommand,
                                 statusQuery(deviceId), &response, &error);
        const QJsonObject status = datapointsFromResponse(response);
        if (!guard) return;
        QMetaObject::invokeMethod(guard, [guard, deviceId, ok, status, error] {
            if (!guard) return;
            guard->statusInFlight_.remove(deviceId);
            if (!ok || status.isEmpty()) {
                // The device only serves one local connection; give it room
                // before the next attempt instead of retrying in a burst.
                guard->statusRetryAfter_.insert(
                    deviceId, QDateTime::currentMSecsSinceEpoch() + 2500);
                tuyaLog(QStringLiteral("STATUS: query for %1 failed: %2")
                            .arg(deviceId, ok ? QStringLiteral("device returned no datapoints") : error));
                return;
            }
            guard->statusRetryAfter_.remove(deviceId);
            guard->publishStatus(deviceId, status);
        }, Qt::QueuedConnection);
    }));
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
        QMutexLocker requestLock(device.requestMutex.data());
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
                guard->publishStatus(deviceId, status);
                return;
            }
            const auto deviceIt = guard->devices_.constFind(deviceId);
            if (deviceIt == guard->devices_.cend()) return;
            for (auto dp = status.constBegin(); dp != status.constEnd(); ++dp) {
                const QString dpId = dp.key();
                if (!guard->learningBaseline_.contains(dpId)
                    || guard->learningBaseline_.value(dpId) == dp.value())
                    continue;
                bool numeric = false;
                dpId.toUInt(&numeric);
                if (!numeric) continue;
                guard->publishStatus(deviceId, status);
                guard->stopDatapointLearning();
                emit guard->datapointLearned(deviceId, dpId, dp.value());
                return;
            }
            guard->learningBaseline_ = status;
            guard->publishStatus(deviceId, status);
        }, Qt::QueuedConnection);
    }));
}
