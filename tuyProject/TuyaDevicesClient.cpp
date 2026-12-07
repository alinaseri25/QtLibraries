#include "TuyaDevicesClient.h"

#include <QDateTime>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <array>

namespace {
constexpr auto kQrGateway = "https://apigw.iotbing.com";
constexpr int kPollIntervalMs = 2500;
constexpr int kMaxPollAttempts = 60;

QByteArray compactJson(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray hmacSha256(const QByteArray &key, const QByteArray &message)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> out{};
    unsigned int outLength = 0;
    if (!HMAC(EVP_sha256(), key.constData(), key.size(),
              reinterpret_cast<const unsigned char *>(message.constData()),
              static_cast<size_t>(message.size()), out.data(), &outLength))
        return {};
    return QByteArray(reinterpret_cast<const char *>(out.data()), static_cast<int>(outLength));
}

QByteArray encryptPayload(const QByteArray &plain, const QByteArray &secret)
{
    std::array<unsigned char, 12> nonce{};
    if (RAND_bytes(nonce.data(), static_cast<int>(nonce.size())) != 1)
        return {};

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    QByteArray cipher(plain.size() + 16, '\0');
    int written = 0;
    int tail = 0;
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) == 1
        && EVP_EncryptInit_ex(ctx, nullptr, nullptr,
            reinterpret_cast<const unsigned char *>(secret.constData()), nonce.data()) == 1
        && EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char *>(cipher.data()), &written,
            reinterpret_cast<const unsigned char *>(plain.constData()), plain.size()) == 1
        && EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(cipher.data()) + written, &tail) == 1;
    if (ok) {
        written += tail;
        cipher.resize(written + 16);
        ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, cipher.data() + written) == 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok)
        return {};
    QByteArray wire(reinterpret_cast<const char *>(nonce.data()), static_cast<int>(nonce.size()));
    wire += cipher;
    return wire.toBase64();
}

bool decryptPayload(const QByteArray &encoded, const QByteArray &secret, QByteArray *plain)
{
    const QByteArray wire = QByteArray::fromBase64(encoded);
    if (wire.size() < 28)
        return false;
    const QByteArray nonce = wire.left(12);
    const QByteArray ciphertext = wire.mid(12, wire.size() - 28);
    const QByteArray tag = wire.right(16);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return false;
    plain->resize(ciphertext.size());
    int written = 0;
    int tail = 0;
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, nonce.size(), nullptr) == 1
        && EVP_DecryptInit_ex(ctx, nullptr, nullptr,
            reinterpret_cast<const unsigned char *>(secret.constData()),
            reinterpret_cast<const unsigned char *>(nonce.constData())) == 1
        && EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(plain->data()), &written,
            reinterpret_cast<const unsigned char *>(ciphertext.constData()), ciphertext.size()) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, tag.size(),
            const_cast<char *>(tag.constData())) == 1
        && EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(plain->data()) + written, &tail) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        plain->clear();
        return false;
    }
    plain->resize(written + tail);
    return true;
}

QString errorText(const QJsonObject &response)
{
    const QString code = response.value(QStringLiteral("code")).toVariant().toString();
    const QString msg = response.value(QStringLiteral("msg")).toString();
    return code.isEmpty() ? msg : QStringLiteral("%1: %2").arg(code, msg);
}
}

TuyaDevicesClient::TuyaDevicesClient(QObject *parent) : QObject(parent)
{
    pollTimer_.setInterval(kPollIntervalMs);
    connect(&pollTimer_, &QTimer::timeout, this, &TuyaDevicesClient::pollLogin);
}

TuyaDevicesClient::~TuyaDevicesClient() = default;

bool TuyaDevicesClient::setProxyConfiguration(bool enabled, const QString &type,
                                              const QString &host, int port,
                                              const QString &username,
                                              const QString &password)
{
    if (!enabled) {
        network_.setProxy(QNetworkProxy::NoProxy);
        return true;
    }

    const QString normalizedType = type.trimmed().toLower();
    const QString normalizedHost = host.trimmed();
    if (normalizedHost.isEmpty() || port < 1 || port > 65535)
        return false;

    QNetworkProxy::ProxyType proxyType;
    if (normalizedType == QStringLiteral("http"))
        proxyType = QNetworkProxy::HttpProxy;
    else if (normalizedType == QStringLiteral("socks5"))
        proxyType = QNetworkProxy::Socks5Proxy;
    else
        return false;

    network_.setProxy(QNetworkProxy(proxyType, normalizedHost,
                                    static_cast<quint16>(port), username, password));
    return true;
}

void TuyaDevicesClient::start(const QString &clientId, const QString &userCode,
                              const QString &schema, const QString &qrScheme)
{
    cancel();
    if (clientId.trimmed().isEmpty() || userCode.trimmed().isEmpty()) {
        fail(QStringLiteral("clientId and User Code are required"));
        return;
    }
    clientId_ = clientId.trimmed();
    userCode_ = userCode.trimmed();
    schema_ = schema.trimmed().isEmpty() ? QStringLiteral("haauthorize") : schema.trimmed();
    qrScheme_ = qrScheme.trimmed().isEmpty() ? QStringLiteral("tuyaSmart") : qrScheme.trimmed();
    busy_ = true;
    pollAttempts_ = 0;
    emit progressChanged(QStringLiteral("Requesting Tuya QR login token"));
    requestQrCode();
}

void TuyaDevicesClient::cancel()
{
    ++generation_;
    pollTimer_.stop();
    busy_ = false;
    pollInFlight_ = false;
    const auto replies = network_.findChildren<QNetworkReply *>();
    for (QNetworkReply *reply : replies)
        reply->abort();
    qrToken_.clear();
    clearSession();
    homes_ = {};
    devices_ = {};
    exportDevices_ = {};
}

void TuyaDevicesClient::requestQrCode()
{
    const quint64 generation = generation_;
    QUrl url(QString::fromLatin1(kQrGateway) + QStringLiteral("/v1.0/m/life/home-assistant/qrcode/tokens"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("clientid"), clientId_);
    query.addQueryItem(QStringLiteral("usercode"), userCode_);
    query.addQueryItem(QStringLiteral("schema"), schema_);
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = network_.post(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        const QByteArray bytes = reply->readAll();
        const auto netError = reply->error();
        const QString netMessage = reply->errorString();
        reply->deleteLater();
        if (generation != generation_ || !busy_) return;
        if (netError != QNetworkReply::NoError) {
            fail(QStringLiteral("QR request failed: %1").arg(netMessage));
            return;
        }
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            fail(QStringLiteral("Tuya returned invalid QR response"));
            return;
        }
        const QJsonObject response = doc.object();
        qrToken_ = response.value(QStringLiteral("result")).toObject()
                       .value(QStringLiteral("qrcode")).toString();
        if (!response.value(QStringLiteral("success")).toBool() || qrToken_.isEmpty()) {
            fail(errorText(response), response.value(QStringLiteral("code")).toInt());
            return;
        }
        emit qrCodeReady(qrToken_, QStringLiteral("%1--qrLogin?token=%2").arg(qrScheme_, qrToken_));
        emit progressChanged(QStringLiteral("Scan the QR code with Smart Life or Tuya Smart"));
        pollTimer_.start();
    });
}

void TuyaDevicesClient::pollLogin()
{
    if (!busy_ || pollInFlight_ || qrToken_.isEmpty())
        return;
    if (++pollAttempts_ > kMaxPollAttempts) {
        fail(QStringLiteral("QR login timed out; start again to request a new QR token"));
        return;
    }
    QUrl url(QString::fromLatin1(kQrGateway) + QStringLiteral("/v1.0/m/life/home-assistant/qrcode/tokens/")
             + QString::fromUtf8(QUrl::toPercentEncoding(qrToken_)));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("clientid"), clientId_);
    query.addQueryItem(QStringLiteral("usercode"), userCode_);
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    QNetworkReply *reply = network_.get(request);
    pollInFlight_ = true;
    const quint64 generation = generation_;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        const QByteArray bytes = reply->readAll();
        const auto netError = reply->error();
        const QString netMessage = reply->errorString();
        reply->deleteLater();
        if (generation != generation_ || !busy_)
            return;
        pollInFlight_ = false;
        if (netError != QNetworkReply::NoError) {
            emit progressChanged(QStringLiteral("Waiting for QR approval: %1").arg(netMessage));
            return;
        }
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            emit progressChanged(QStringLiteral("Waiting for QR approval"));
            return;
        }
        const QJsonObject response = doc.object();
        if (!response.value(QStringLiteral("success")).toBool()) {
            // The SDK returns failure while the user has not completed the scan.
            emit progressChanged(QStringLiteral("Waiting for QR approval"));
            return;
        }
        pollTimer_.stop();
        QJsonObject info = response.value(QStringLiteral("result")).toObject();
        info.insert(QStringLiteral("t"), response.value(QStringLiteral("t")));
        acceptLogin(info);
    });
}

void TuyaDevicesClient::acceptLogin(const QJsonObject &info)
{
    endpoint_ = info.value(QStringLiteral("endpoint")).toString(
        info.value(QStringLiteral("end_point")).toString());
    if (endpoint_.isEmpty()) {
        fail(QStringLiteral("Login response did not include a regional endpoint"));
        return;
    }
    if (!endpoint_.startsWith(QStringLiteral("https://")))
        endpoint_.prepend(QStringLiteral("https://"));
    while (endpoint_.endsWith(QLatin1Char('/')))
        endpoint_.chop(1);
    terminalId_ = info.value(QStringLiteral("terminal_id")).toString(
        info.value(QStringLiteral("terminalId")).toString());
    uid_ = info.value(QStringLiteral("uid")).toString();
    accessToken_ = info.value(QStringLiteral("access_token")).toString(
        info.value(QStringLiteral("accessToken")).toString());
    refreshToken_ = info.value(QStringLiteral("refresh_token")).toString(
        info.value(QStringLiteral("refreshToken")).toString());
    const qint64 issuedAt = info.value(QStringLiteral("t")).toVariant().toLongLong();
    qint64 expiresIn = info.value(QStringLiteral("expire_time")).toVariant().toLongLong();
    if (expiresIn <= 0)
        expiresIn = info.value(QStringLiteral("expireTime")).toVariant().toLongLong();
    tokenExpiresAtMs_ = issuedAt + expiresIn * 1000;
    if (accessToken_.isEmpty() || refreshToken_.isEmpty() || terminalId_.isEmpty()) {
        fail(QStringLiteral("Login response is missing required token or terminal fields"));
        return;
    }
    QJsonObject token;
    token.insert(QStringLiteral("t"), issuedAt);
    token.insert(QStringLiteral("uid"), uid_);
    token.insert(QStringLiteral("expire_time"), expiresIn);
    token.insert(QStringLiteral("access_token"), accessToken_);
    token.insert(QStringLiteral("refresh_token"), refreshToken_);
    token.insert(QStringLiteral("terminal_id"), terminalId_);
    token.insert(QStringLiteral("endpoint"), endpoint_);
    emit tokenUpdated(token);
    emit progressChanged(QStringLiteral("Login approved; reading homes and devices"));
    fetchHomes();
}

void TuyaDevicesClient::fetchHomes()
{
    apiRequest("GET", QStringLiteral("/v1.0/m/life/users/homes"), {}, {},
        [this](bool ok, const QJsonObject &response, const QString &message, int code) {
            if (!ok) { fail(message, code); return; }
            const QJsonValue result = response.value(QStringLiteral("result"));
            if (!result.isArray()) { fail(QStringLiteral("Homes response has no result array")); return; }
            homes_ = result.toArray();
            devices_ = {};
            exportDevices_ = {};
            currentHomeIndex_ = 0;
            fetchDevicesForHome(0);
        });
}

void TuyaDevicesClient::fetchDevicesForHome(int homeIndex)
{
    if (homeIndex >= homes_.size()) {
        currentDeviceIndex_ = 0;
        fetchDeviceEnrichment(0);
        return;
    }
    currentHomeIndex_ = homeIndex;
    const QString homeId = homes_.at(homeIndex).toObject()
        .value(QStringLiteral("ownerId")).toVariant().toString();
    QJsonObject params;
    params.insert(QStringLiteral("homeId"), homeId);
    apiRequest("GET", QStringLiteral("/v1.0/m/life/ha/home/devices"), params, {},
        [this, homeIndex](bool ok, const QJsonObject &response, const QString &message, int code) {
            if (!ok) { fail(message, code); return; }
            const QJsonValue result = response.value(QStringLiteral("result"));
            if (!result.isArray()) { fail(QStringLiteral("Device response has no result array")); return; }
            for (const QJsonValue &value : result.toArray()) {
                if (!value.isObject()) continue;
                const QJsonObject device = value.toObject();
                const QString id = device.value(QStringLiteral("id")).toString();
                bool duplicate = false;
                for (const QJsonValue &existing : devices_)
                    if (existing.toObject().value(QStringLiteral("id")).toString() == id) { duplicate = true; break; }
                if (!duplicate) devices_.append(device);
            }
            fetchDevicesForHome(homeIndex + 1);
        });
}

void TuyaDevicesClient::fetchDeviceEnrichment(int deviceIndex)
{
    if (deviceIndex >= devices_.size()) {
        finishDevices();
        return;
    }
    currentDeviceIndex_ = deviceIndex;
    QJsonObject device = devices_.at(deviceIndex).toObject();
    const QString id = device.value(QStringLiteral("id")).toString();
    emit progressChanged(QStringLiteral("Reading device %1 of %2").arg(deviceIndex + 1).arg(devices_.size()));
    apiRequest("GET", QStringLiteral("/v1.1/m/life/%1/specifications").arg(id), {}, {},
        [this, deviceIndex, id, device](bool ok, const QJsonObject &specResponse, const QString &message, int code) mutable {
            if (!ok) { fail(message, code); return; }
            if (specResponse.value(QStringLiteral("success")).toBool())
                device.insert(QStringLiteral("specifications"), specResponse.value(QStringLiteral("result")));
            apiRequest("GET", QStringLiteral("/v1.0/m/life/ha/%1/code/custom-type").arg(id), {}, {},
                [this, deviceIndex, device](bool customOk, const QJsonObject &customResponse, const QString &customMessage, int customCode) mutable {
                    if (!customOk) { fail(customMessage, customCode); return; }
                    if (customResponse.value(QStringLiteral("success")).toBool())
                        device.insert(QStringLiteral("custom_type"), customResponse.value(QStringLiteral("result")));
                    apiRequest("GET", QStringLiteral("/v1.0/m/life/ha/%1/dp-report-types").arg(
                                    device.value(QStringLiteral("id")).toString()), {}, {},
                        [this, deviceIndex, device](bool reportOk, const QJsonObject &reportResponse, const QString &reportMessage, int reportCode) mutable {
                            if (!reportOk) { fail(reportMessage, reportCode); return; }
                            if (reportResponse.value(QStringLiteral("success")).toBool())
                                device.insert(QStringLiteral("dp_report_types"), reportResponse.value(QStringLiteral("result")));
                            devices_[deviceIndex] = device;
                            QJsonObject out;
                            out.insert(QStringLiteral("name"), device.value(QStringLiteral("name")));
                            out.insert(QStringLiteral("id"), device.value(QStringLiteral("id")));
                            out.insert(QStringLiteral("key"), device.value(QStringLiteral("local_key")));
                            // The cloud-side `ip` field is not guaranteed to be the
                            // device's LAN address. Keep the local endpoint unset;
                            // it must be discovered on the LAN or entered by the user.
                            out.insert(QStringLiteral("ip"), QString());
                            out.insert(QStringLiteral("version"), device.value(QStringLiteral("version")));
                            out.insert(QStringLiteral("product_id"), device.value(QStringLiteral("product_id")));
                            out.insert(QStringLiteral("raw"), device);
                            exportDevices_.append(out);
                            fetchDeviceEnrichment(deviceIndex + 1);
                        });
                });
        });
}

void TuyaDevicesClient::finishDevices()
{
    busy_ = false;
    const QByteArray json = QJsonDocument(exportDevices_).toJson(QJsonDocument::Indented);
    emit devicesReady(QString::fromUtf8(json));
    emit progressChanged(QStringLiteral("Device list complete"));
}

void TuyaDevicesClient::apiRequest(const QByteArray &method, const QString &path,
                                   const QJsonObject &params, const QJsonObject &body,
                                   JsonCallback callback, bool allowRefresh)
{
    if (allowRefresh && tokenExpiresAtMs_ > 0 && tokenExpiresAtMs_ - 60000 <= QDateTime::currentMSecsSinceEpoch()) {
        refreshTokenThen(method, path, params, body, std::move(callback));
        return;
    }
    sendSignedRequest(method, path, params, body, std::move(callback));
}

void TuyaDevicesClient::refreshTokenThen(const QByteArray &method, const QString &path,
                                         const QJsonObject &params, const QJsonObject &body,
                                         JsonCallback callback)
{
    sendSignedRequest("GET", QStringLiteral("/v1.0/m/token/") + refreshToken_, {}, {},
        [this, method, path, params, body, callback = std::move(callback)]
        (bool ok, const QJsonObject &response, const QString &message, int code) mutable {
            if (!ok) { callback(false, {}, message, code); return; }
            const QJsonObject result = response.value(QStringLiteral("result")).toObject();
            accessToken_ = result.value(QStringLiteral("accessToken")).toString();
            refreshToken_ = result.value(QStringLiteral("refreshToken")).toString();
            uid_ = result.value(QStringLiteral("uid")).toString(uid_);
            const qint64 expires = result.value(QStringLiteral("expireTime")).toVariant().toLongLong();
            tokenExpiresAtMs_ = response.value(QStringLiteral("t")).toVariant().toLongLong() + expires * 1000;
            QJsonObject token;
            token.insert(QStringLiteral("t"), response.value(QStringLiteral("t")));
            token.insert(QStringLiteral("expire_time"), expires);
            token.insert(QStringLiteral("uid"), uid_);
            token.insert(QStringLiteral("access_token"), accessToken_);
            token.insert(QStringLiteral("refresh_token"), refreshToken_);
            token.insert(QStringLiteral("terminal_id"), terminalId_);
            token.insert(QStringLiteral("endpoint"), endpoint_);
            emit tokenUpdated(token);
            apiRequest(method, path, params, body, std::move(callback), false);
        });
}

void TuyaDevicesClient::sendSignedRequest(const QByteArray &method, const QString &path,
                                          const QJsonObject &params, const QJsonObject &body,
                                          JsonCallback callback)
{
    const quint64 generation = generation_;
    const QByteArray requestId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower().toUtf8();
    const QByteArray hashKey = QCryptographicHash::hash(requestId + refreshToken_.toUtf8(), QCryptographicHash::Md5).toHex();
    const QByteArray secret = hmacSha256(requestId, hashKey).toHex().left(16);
    const QByteArray queryEnc = params.isEmpty() ? QByteArray() : encryptPayload(compactJson(params), secret);
    const QByteArray bodyEnc = body.isEmpty() ? QByteArray() : encryptPayload(compactJson(body), secret);
    if ((!params.isEmpty() && queryEnc.isEmpty()) || (!body.isEmpty() && bodyEnc.isEmpty())) {
        callback(false, {}, QStringLiteral("Could not encrypt Tuya request"), 0);
        return;
    }
    const QString timestamp = QString::number(QDateTime::currentMSecsSinceEpoch());
    // The SDK sends an empty X-sid header but excludes it from the signature.
    QByteArray signInput = QByteArrayLiteral("X-appKey=") + clientId_.toUtf8()
        + QByteArrayLiteral("||X-requestId=") + requestId
        + QByteArrayLiteral("||X-time=") + timestamp.toUtf8();
    if (!accessToken_.isEmpty()) signInput += "||X-token=" + accessToken_.toUtf8();
    signInput += queryEnc + bodyEnc;
    const QByteArray signature = hmacSha256(hashKey, signInput).toHex();

    QUrl url(endpoint_ + path);
    if (!params.isEmpty()) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("encdata"), QString::fromLatin1(queryEnc));
        url.setQuery(query);
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(60000);
    request.setRawHeader("X-appKey", clientId_.toUtf8());
    request.setRawHeader("X-requestId", requestId);
    request.setRawHeader("X-sid", QByteArray());
    request.setRawHeader("X-time", timestamp.toUtf8());
    if (!accessToken_.isEmpty())
        request.setRawHeader("X-token", accessToken_.toUtf8());
    request.setRawHeader("X-sign", signature);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    const QByteArray payload = body.isEmpty() ? QByteArray() : QByteArray("{\"encdata\":\"") + bodyEnc + "\"}";
    QNetworkReply *reply = method == "GET" ? network_.get(request)
        : method == "POST" ? network_.post(request, payload)
        : network_.sendCustomRequest(request, method, payload);
    connect(reply, &QNetworkReply::finished, this, [this, reply, callback = std::move(callback), secret, generation]() mutable {
        const QByteArray bytes = reply->readAll();
        const auto networkError = reply->error();
        const QString networkMessage = reply->errorString();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (generation != generation_)
            return;
        if (networkError != QNetworkReply::NoError) {
            callback(false, {}, QStringLiteral("Tuya network request failed (HTTP %1): %2").arg(httpStatus).arg(networkMessage), httpStatus);
            return;
        }
        QJsonParseError parseError;
        QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            callback(false, {}, QStringLiteral("Tuya returned invalid JSON"), httpStatus);
            return;
        }
        QJsonObject response = doc.object();
        if (!response.value(QStringLiteral("success")).toBool()) {
            callback(false, {}, errorText(response), response.value(QStringLiteral("code")).toInt());
            return;
        }
        const QJsonValue result = response.value(QStringLiteral("result"));
        if (result.isString() && !result.toString().isEmpty()) {
            QByteArray plain;
            if (!decryptPayload(result.toString().toLatin1(), secret, &plain)) {
                callback(false, {}, QStringLiteral("Could not decrypt Tuya API response"), 0);
                return;
            }
            QJsonParseError resultError;
            const QJsonDocument resultDoc = QJsonDocument::fromJson(plain, &resultError);
            if (resultError.error == QJsonParseError::NoError) {
                if (resultDoc.isObject()) response.insert(QStringLiteral("result"), resultDoc.object());
                else if (resultDoc.isArray()) response.insert(QStringLiteral("result"), resultDoc.array());
            } else {
                response.insert(QStringLiteral("result"), QString::fromUtf8(plain));
            }
        }
        callback(true, response, {}, 0);
    });
}

void TuyaDevicesClient::fail(const QString &message, int code)
{
    ++generation_;
    pollTimer_.stop();
    busy_ = false;
    pollInFlight_ = false;
    const auto replies = network_.findChildren<QNetworkReply *>();
    for (QNetworkReply *reply : replies)
        reply->abort();
    emit errorOccurred(message.isEmpty() ? QStringLiteral("Unknown Tuya error") : message, code);
}

void TuyaDevicesClient::clearSession()
{
    endpoint_.clear();
    terminalId_.clear();
    accessToken_.clear();
    refreshToken_.clear();
    uid_.clear();
    tokenExpiresAtMs_ = 0;
}
