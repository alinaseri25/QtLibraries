#include "voiceengine.h"

VoiceEngine::VoiceEngine(QObject *parent)
    : QObject(parent)
{
    mediaDevices = new QMediaDevices(this);
    connect(mediaDevices, &QMediaDevices::audioInputsChanged,
            this, &VoiceEngine::fillAudioDevices);
    fillAudioDevices();
}

VoiceEngine::~VoiceEngine()
{
    release();
}

void VoiceEngine::release()
{
    running = false;

    if (audio) {
        audio->stop();
        delete audio;
        audio = nullptr;
    }
    audioIO = nullptr;

    if (recognizer) {
        vosk_recognizer_free(recognizer);
        recognizer = nullptr;
    }

    if (model) {
        vosk_model_free(model);
        model = nullptr;
    }
}

void VoiceEngine::fillAudioDevices()
{
    devices = QMediaDevices::audioInputs();
    emit audioDevicesChanged();
}

// =====================================================================
//  INITIALIZE
// =====================================================================
bool VoiceEngine::initialize(const QString &modelPath)
{
    release();

    vosk_set_log_level(0);
    qDebug() << "[VOICE] Loading Vosk model:" << modelPath;

    model = vosk_model_new(modelPath.toUtf8());
    if (!model) {
        qDebug() << "[VOICE] ERROR: Failed to load Vosk model.";
        return false;
    }

    recognizer = vosk_recognizer_new(model, 16000.0);
    if (!recognizer) {
        qDebug() << "[VOICE] ERROR: Failed to create recognizer.";
        return false;
    }

    qDebug() << "[VOICE] Vosk initialized in FULL MODEL MODE.";
    return true;
}


// =====================================================================
//  START AUDIO CAPTURE
// =====================================================================
bool VoiceEngine::start(int deviceId)
{
    if (!model || !recognizer) {
        qDebug() << "[VOICE] ERROR: Engine not initialized.";
        return false;
    }

    if (running) {
        qDebug() << "[VOICE] WARNING: Audio capture is already running.";
        return true;
    }

    devices = QMediaDevices::audioInputs();

    QAudioDevice selected = QMediaDevices::defaultAudioInput();
    if (deviceId >= 0 && deviceId < devices.size()) {
        selected = devices.at(deviceId);
    } else if (deviceId >= devices.size()) {
        qWarning() << "[VOICE] WARNING: Requested input device index" << deviceId
                   << "is out of range, using default device.";
    }

    if (selected.isNull()) {
        qDebug() << "[VOICE] ERROR: No audio input device available.";
        return false;
    }

    qDebug() << "[VOICE] Using input device:" << selected.description() << selected.id();

    format.setSampleRate(16000);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);

    if (!selected.isFormatSupported(format)) {
        qWarning() << "[VOICE] WARNING: Device does not report 16 kHz mono Int16 support, trying anyway.";
    }

    audio = new QAudioSource(selected, format, this);
    audioIO = audio->start();
    if (!audioIO) {
        qDebug() << "[VOICE] ERROR: Failed to start audio input.";
        return false;
    }

    connect(audioIO, &QIODevice::readyRead, this, &VoiceEngine::processAudio);

    qDebug() << "[VOICE] Capture format:" << audio->format().sampleRate()
             << "Hz," << audio->format().channelCount() << "ch,"
             << audio->format().sampleFormat();

    running = true;
    qDebug() << "[VOICE] Audio capture started.";
    return true;
}


// =====================================================================
//  PROCESS AUDIO
// =====================================================================
void VoiceEngine::processAudio()
{
    if (!running || !audioIO)
        return;

    QByteArray data = audioIO->readAll();
    if (data.isEmpty())
        return;

    // تشخیص سطح صدا برای عیب‌یابی ورودی میکروفون (هر ~۲ ثانیه یک‌بار)
    static qint64 totalBytes = 0;
    static qint64 peak = 0;
    const qint16 *samples = reinterpret_cast<const qint16 *>(data.constData());
    const int sampleCount = data.size() / 2;
    for (int i = 0; i < sampleCount; ++i) {
        const qint64 v = qAbs(static_cast<qint64>(samples[i]));
        if (v > peak) peak = v;
    }
    totalBytes += data.size();
    if (totalBytes >= 32000) { // ~1 ثانیه صدا با 16kHz/Int16
        qDebug() << "[VOICE] Input level peak:" << peak << "(0-32768)";
        totalBytes = 0;
        peak = 0;
    }

    int ok = vosk_recognizer_accept_waveform(recognizer,
                                             data.constData(),
                                             data.size());

    QJsonParseError jsonParseError;
    if (ok) {
        QByteArray res = vosk_recognizer_result(recognizer);
        finalResultDoc = QJsonDocument::fromJson(res,&jsonParseError);
        if(jsonParseError.error == QJsonParseError::NoError)
        {
            if(finalResultDoc.object().value("text").toString("") != "")
            {
                emit finalResult(finalResultDoc);
            }
        }
    } else {
        QByteArray partial = vosk_recognizer_partial_result(recognizer);
        partialResultDoc = QJsonDocument::fromJson(partial,&jsonParseError);
        if(jsonParseError.error == QJsonParseError::NoError)
        {
            if(partialResultDoc.object().value("partial").toString("") != "")
            {
                emit partialResult(partialResultDoc);
            }
        }
    }
}


// =====================================================================
//  STOP AUDIO
// =====================================================================
void VoiceEngine::stop()
{
    running = false;

    if (audio) {
        audio->stop();
        delete audio;
        audio = nullptr;
    }
    audioIO = nullptr;

    qDebug() << "[VOICE] Audio stopped.";
}


// =====================================================================
//  GRAMMAR CONTROL
// =====================================================================
void VoiceEngine::enableGrammar(const QStringList &words)
{
    if (!recognizer) return;

    QJsonArray array;

    for(const QString &str : words)
    {
        const QString trimmed = str.trimmed();
        if (!trimmed.isEmpty())
            array.append(QJsonValue(trimmed));
    }
    if (array.isEmpty())
        return;

    if (grammerDoc)
    {
        delete grammerDoc;
        grammerDoc = nullptr;
    }
    grammerDoc = new QJsonDocument(array);

    const QByteArray grammarJson = grammerDoc->toJson(QJsonDocument::Compact);
    VoskRecognizer *grammarRecognizer = vosk_recognizer_new_grm(model, 16000.0, grammarJson.constData());
    if (!grammarRecognizer) {
        qWarning() << "[VOICE] ERROR: Failed to create grammar recognizer. Keeping previous recognizer.";
        return;
    }

    vosk_recognizer_free(recognizer);
    recognizer = grammarRecognizer;

    qDebug() << "[VOICE] Grammar ENABLED:" << *grammerDoc;
}

void VoiceEngine::disableGrammar()
{
    if (!model)
        return;

    if (!recognizer)
    {
        return;
    }
    vosk_recognizer_free(recognizer);
    recognizer = nullptr;

    if (grammerDoc)
    {
        delete grammerDoc;
        grammerDoc = nullptr;
    }

    recognizer = vosk_recognizer_new(model, 16000.0);

    qDebug() << "[VOICE] Grammar DISABLED → FULL MODEL restored.";
}

QList<QAudioDevice> *VoiceEngine::getAudioDevices()
{
    return &devices;
}

QList<QAudioDevice> VoiceEngine::audioDevices() const
{
    return devices;
}

QStringList VoiceEngine::audioDeviceNames() const
{
    QStringList names;
    names.reserve(devices.size());
    for (const QAudioDevice &device : devices) {
        const QString description = device.description().trimmed();
        names.append(description.isEmpty() ? QString::fromUtf8(device.id()) : description);
    }
    return names;
}

int VoiceEngine::defaultAudioDeviceIndex() const
{
    const QAudioDevice defaultDevice = QMediaDevices::defaultAudioInput();
    if (defaultDevice.isNull())
        return devices.isEmpty() ? -1 : 0;

    for (int i = 0; i < devices.size(); ++i) {
        if (devices.at(i).id() == defaultDevice.id())
            return i;
    }
    return devices.isEmpty() ? -1 : 0;
}
