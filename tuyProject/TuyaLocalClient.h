#pragma once

#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QJsonValue>
#include <QSet>
#include <QMutex>
#include <QList>
#include <QUdpSocket>
#include <QHostAddress>
#include <QString>
#include <QTimer>
#include <QAtomicInt>
#include <QSharedPointer>
#include <QThreadPool>
#include <QVariant>
#include <functional>

// LAN-only Tuya control client. It never calls the Tuya cloud APIs.
class TuyaLocalClient final : public QObject
{
    Q_OBJECT
public:
    struct Device {
        QString id;
        QString name;
        QString ip;
        QString key;
        QString version;
        QJsonArray functions;
        QJsonArray statuses;
        QSharedPointer<QMutex> requestMutex;
    };

    explicit TuyaLocalClient(QObject *parent = nullptr);

    void setDevicesJson(const QString &json);
    QString datapointsJson(const QString &deviceId) const;
    void sendDatapoints(const QString &deviceId, const QJsonObject &datapoints);
    Q_INVOKABLE void discoverLocalIp(const QString &deviceId);
    Q_INVOKABLE void sendDatapoint(const QString &deviceId, const QString &code,
                                   const QVariant &value);
    Q_INVOKABLE void startDatapointLearning(const QString &deviceId);
    Q_INVOKABLE void stopDatapointLearning();

signals:
    void commandFinished(const QString &deviceId, bool success,
                         const QString &message, int code);
    void datapointLearned(const QString &deviceId, const QString &code,
                          const QJsonValue &value);
    void datapointsUpdated(const QString &deviceId, const QString &statusJson);
    void errorOccurred(const QString &message, int code);
    void localIpDiscoveryProgress(const QString &deviceId, const QString &message);
    void localIpDiscoveryFinished(const QString &deviceId, bool found,
                                  const QString &ipAddress, const QString &protocolVersion,
                                  const QString &message);
    void localDeviceDiscovered(const QString &deviceId, const QString &ipAddress,
                               const QString &protocolVersion);

private:
    void pollLearning();
    void pollStatuses();
    void autoDiscoverMissingIps();
    void requestStatus(const QString &deviceId);
    void publishStatus(const QString &deviceId, const QJsonObject &status);
    void startUdpListener();
    void onUdpReadyRead();
    void handleBroadcast(const QByteArray &datagram, const QHostAddress &sender,
                         quint16 localPort);
    QHash<QString, Device> devices_;
    QTimer learningTimer_;
    QTimer statusTimer_;
    QTimer autoDiscoverTimer_;
    QList<QUdpSocket *> udpSockets_;
    QString learningDeviceId_;
    QJsonObject learningBaseline_;
    bool learningInFlight_ = false;
    QSet<QString> statusInFlight_;
    QHash<QString, qint64> lastStatusRequest_;
    QHash<QString, qint64> statusRetryAfter_;
    QHash<QString, qint64> lastAutoDiscover_;
    QHash<QString, QJsonObject> latestStatuses_;
    QThreadPool discoveryPool_;
    QString discoveringDeviceId_;
    QString discoverySavedIpError_;
    int discoveryGeneration_ = 0;
    int discoveryRemaining_ = 0;
    bool discoveryFound_ = false;
    QSharedPointer<QAtomicInt> discoveryCancelled_;
};
