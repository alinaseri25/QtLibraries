#pragma once

#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QJsonValue>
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
    void errorOccurred(const QString &message, int code);
    void localIpDiscoveryProgress(const QString &deviceId, const QString &message);
    void localIpDiscoveryFinished(const QString &deviceId, bool found,
                                  const QString &ipAddress, const QString &message);

private:
    void pollLearning();
    QHash<QString, Device> devices_;
    QTimer learningTimer_;
    QString learningDeviceId_;
    QJsonObject learningBaseline_;
    bool learningInFlight_ = false;
    QThreadPool discoveryPool_;
    QString discoveringDeviceId_;
    int discoveryGeneration_ = 0;
    int discoveryRemaining_ = 0;
    bool discoveryFound_ = false;
    QSharedPointer<QAtomicInt> discoveryCancelled_;
};
