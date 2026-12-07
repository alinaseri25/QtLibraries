#pragma once

#include <QObject>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QTimer>
#include <functional>

class QNetworkReply;

// Asynchronous Qt client for the QR-based flow used by
// tuya-device-sharing-sdk 0.2.15. All public methods must be called from this
// object's thread. Network work is performed by QNetworkAccessManager and
// results are delivered through signals; no event-loop thread is blocked.
class TuyaDevicesClient final : public QObject
{
    Q_OBJECT
public:
    explicit TuyaDevicesClient(QObject *parent = nullptr);
    ~TuyaDevicesClient() override;

    // userCode is shown in the Smart Life/Tuya Smart app under Account and
    // Security. clientId and schema are supplied by the integration using this
    // library (the Home Assistant values are not embedded here).
    Q_INVOKABLE void start(const QString &clientId,
                           const QString &userCode,
                           const QString &schema = QStringLiteral("haauthorize"),
                           const QString &qrScheme = QStringLiteral("tuyaSmart"));
    Q_INVOKABLE void cancel();

    // Applies to every request issued by this Tuya client, including QR login,
    // polling, token refresh and device discovery. Supported types: "http"
    // (including HTTPS CONNECT) and "socks5". Disabled mode bypasses proxies.
    bool setProxyConfiguration(bool enabled, const QString &type,
                               const QString &host, int port,
                               const QString &username = {},
                               const QString &password = {});

signals:
    void qrCodeReady(const QString &token, const QString &qrPayload);
    void progressChanged(const QString &message);
    void tokenUpdated(const QJsonObject &tokenInfo);
    // JSON is a UTF-8 encoded array. Every element has name, id, key, ip,
    // product_id and raw (the full device record with SDK enrichment).
    void devicesReady(const QString &devicesJson);
    void errorOccurred(const QString &message, int code);

private:
    using JsonCallback = std::function<void(bool, const QJsonObject &, const QString &, int)>;
    using VoidCallback = std::function<void(bool, const QString &, int)>;

    void requestQrCode();
    void pollLogin();
    void acceptLogin(const QJsonObject &info);
    void fetchHomes();
    void fetchDevicesForHome(int homeIndex);
    void fetchDeviceEnrichment(int deviceIndex);
    void finishDevices();
    void apiRequest(const QByteArray &method, const QString &path,
                    const QJsonObject &params, const QJsonObject &body,
                    JsonCallback callback, bool allowRefresh = true);
    void sendSignedRequest(const QByteArray &method, const QString &path,
                           const QJsonObject &params, const QJsonObject &body,
                           JsonCallback callback);
    void refreshTokenThen(const QByteArray &method, const QString &path,
                          const QJsonObject &params, const QJsonObject &body,
                          JsonCallback callback);
    void fail(const QString &message, int code = 0);
    void clearSession();

    QNetworkAccessManager network_;
    QTimer pollTimer_;
    QString clientId_;
    QString userCode_;
    QString schema_;
    QString qrScheme_;
    QString qrToken_;
    QString endpoint_;
    QString terminalId_;
    QString accessToken_;
    QString refreshToken_;
    QString uid_;
    qint64 tokenExpiresAtMs_ = 0;
    int pollAttempts_ = 0;
    int currentHomeIndex_ = 0;
    int currentDeviceIndex_ = 0;
    bool busy_ = false;
    bool pollInFlight_ = false;
    quint64 generation_ = 0;
    QJsonArray homes_;
    QJsonArray devices_;
    QJsonArray exportDevices_;
};

