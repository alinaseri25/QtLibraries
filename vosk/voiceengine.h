#ifndef VOICEENGINE_H
#define VOICEENGINE_H

#include <QObject>
#include <QtMultimedia>
#include <QAudioSource>
#include <QAudioDevice>
#include <QAudioFormat>
#include <QMediaDevices>
#include <QThread>
#include <QByteArray>
#include <QDebug>
#include <QStringList>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

#include <vosk_api.h>

class VoiceEngine : public QObject
{
    Q_OBJECT

public:
    explicit VoiceEngine(QObject *parent = nullptr);
    ~VoiceEngine();

    bool initialize(const QString &modelPath);
    bool start(int deviceId = -1);

    void stop();
    void enableGrammar(const QStringList &words);
    void disableGrammar();

    // Audio input devices
    QList<QAudioDevice> *getAudioDevices(void);
    QList<QAudioDevice> audioDevices() const;
    QStringList audioDeviceNames() const;
    int defaultAudioDeviceIndex() const;

signals:
    void finalResult(const QJsonDocument finalResultDoc);
    void partialResult(const QJsonDocument partialResultDoc);
    void audioDevicesChanged();

private slots:
    void processAudio();

private:
    void release();
    void fillAudioDevices(void);

    VoskModel *model = nullptr;
    VoskRecognizer *recognizer = nullptr;

    QAudioSource *audio = nullptr;
    QIODevice *audioIO = nullptr;

    QMediaDevices *mediaDevices = nullptr;
    QList<QAudioDevice> devices;

    QAudioFormat format;
    bool running = false;

    QJsonDocument *grammerDoc = nullptr;

    QJsonDocument partialResultDoc,finalResultDoc;
};

#endif // VOICEENGINE_H
