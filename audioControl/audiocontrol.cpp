#include "audiocontrol.h"

#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

#ifdef Q_OS_LINUX
#include <QProcess>
#endif

#ifdef Q_OS_WIN
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#endif

namespace {

constexpr auto bridgeClass = "ir/feyzi/localServer/AudioControlBridge";
// Volume change applied by one increase/decrease request.
constexpr double volumeStepPercent = 5.0;

#ifdef Q_OS_ANDROID
bool hasAndroidContext()
{
    return QNativeInterface::QAndroidApplication::context().isValid();
}

// Runs a static int bridge call and returns -1 when the JNI call threw.
jint callBridgeInt(const char *method, const QJniObject &context)
{
    const jint value = QJniObject::callStaticMethod<jint>(
        bridgeClass,
        method,
        "(Landroid/content/Context;)I",
        context.object());
    QJniEnvironment env;
    if (env.checkAndClearExceptions()) {
        qWarning("AudioControl: JNI call %s failed", method);
        return -1;
    }
    return value;
}

bool callBridgeBool(const char *method, const QJniObject &context, bool arg, bool withArg)
{
    jboolean value = JNI_FALSE;
    if (withArg) {
        value = QJniObject::callStaticMethod<jboolean>(
            bridgeClass,
            method,
            "(Landroid/content/Context;Z)Z",
            context.object(),
            static_cast<jboolean>(arg));
    } else {
        value = QJniObject::callStaticMethod<jboolean>(
            bridgeClass,
            method,
            "(Landroid/content/Context;)Z",
            context.object());
    }
    QJniEnvironment env;
    if (env.checkAndClearExceptions()) {
        qWarning("AudioControl: JNI call %s failed", method);
        return false;
    }
    return value == JNI_TRUE;
}
#endif

#ifdef Q_OS_LINUX
enum class LinuxBackend {
    Unknown,
    None,
    Pulse,
    WirePlumber,
    Alsa
};

LinuxBackend &linuxBackendCache()
{
    static LinuxBackend backend = LinuxBackend::Unknown;
    return backend;
}

// Runs a helper tool synchronously. Volume commands are rare, so a short
// blocking call keeps the implementation simple and avoids ordering issues.
bool runTool(const QString &program, const QStringList &arguments, QString *output = nullptr)
{
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    process.start();
    if (!process.waitForStarted(1000))
        return false;
    if (!process.waitForFinished(1500)) {
        process.kill();
        process.waitForFinished(500);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return false;
    if (output)
        *output = QString::fromLocal8Bit(process.readAllStandardOutput());
    return true;
}

LinuxBackend detectLinuxBackend()
{
    LinuxBackend &cached = linuxBackendCache();
    if (cached != LinuxBackend::Unknown && cached != LinuxBackend::None)
        return cached;

    if (!QStandardPaths::findExecutable(QStringLiteral("pactl")).isEmpty()
            && runTool(QStringLiteral("pactl"), {QStringLiteral("info")})) {
        cached = LinuxBackend::Pulse;
        return cached;
    }
    if (!QStandardPaths::findExecutable(QStringLiteral("wpctl")).isEmpty()
            && runTool(QStringLiteral("wpctl"),
                       {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@")})) {
        cached = LinuxBackend::WirePlumber;
        return cached;
    }
    if (!QStandardPaths::findExecutable(QStringLiteral("amixer")).isEmpty()) {
        if (runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("Master")})
                || runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("PCM")})) {
            cached = LinuxBackend::Alsa;
            return cached;
        }
    }
    // Do not cache the failure: the audio server may come up later.
    cached = LinuxBackend::None;
    return cached;
}

void invalidateLinuxBackend()
{
    linuxBackendCache() = LinuxBackend::Unknown;
}

bool linuxAlsaSet(const QString &action)
{
    return runTool(QStringLiteral("amixer"),
                   {QStringLiteral("-q"), QStringLiteral("sset"), QStringLiteral("Master"), action})
        || runTool(QStringLiteral("amixer"),
                   {QStringLiteral("-q"), QStringLiteral("sset"), QStringLiteral("PCM"), action});
}

bool linuxAdjustVolume(bool increase)
{
    const QString delta = (increase ? QStringLiteral("+") : QStringLiteral("-"))
            + QString::number(volumeStepPercent, 'f', 0) + QStringLiteral("%");
    switch (detectLinuxBackend()) {
    case LinuxBackend::Pulse:
        if (runTool(QStringLiteral("pactl"),
                    {QStringLiteral("set-sink-volume"), QStringLiteral("@DEFAULT_SINK@"), delta}))
            return true;
        break;
    case LinuxBackend::WirePlumber: {
        const QString step = QString::number(volumeStepPercent, 'f', 0)
                + (increase ? QStringLiteral("%+") : QStringLiteral("%-"));
        if (runTool(QStringLiteral("wpctl"),
                    {QStringLiteral("set-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@"), step}))
            return true;
        break;
    }
    case LinuxBackend::Alsa:
        if (linuxAlsaSet(delta))
            return true;
        break;
    default:
        break;
    }
    invalidateLinuxBackend();
    return false;
}

bool linuxSetMuted(bool muted)
{
    switch (detectLinuxBackend()) {
    case LinuxBackend::Pulse:
        if (runTool(QStringLiteral("pactl"),
                    {QStringLiteral("set-sink-mute"), QStringLiteral("@DEFAULT_SINK@"),
                     muted ? QStringLiteral("1") : QStringLiteral("0")}))
            return true;
        break;
    case LinuxBackend::WirePlumber:
        if (runTool(QStringLiteral("wpctl"),
                    {QStringLiteral("set-mute"), QStringLiteral("@DEFAULT_AUDIO_SINK@"),
                     muted ? QStringLiteral("1") : QStringLiteral("0")}))
            return true;
        break;
    case LinuxBackend::Alsa:
        if (linuxAlsaSet(muted ? QStringLiteral("mute") : QStringLiteral("unmute")))
            return true;
        break;
    default:
        break;
    }
    invalidateLinuxBackend();
    return false;
}

bool linuxToggleMute()
{
    switch (detectLinuxBackend()) {
    case LinuxBackend::Pulse:
        if (runTool(QStringLiteral("pactl"),
                    {QStringLiteral("set-sink-mute"), QStringLiteral("@DEFAULT_SINK@"),
                     QStringLiteral("toggle")}))
            return true;
        break;
    case LinuxBackend::WirePlumber:
        if (runTool(QStringLiteral("wpctl"),
                    {QStringLiteral("set-mute"), QStringLiteral("@DEFAULT_AUDIO_SINK@"),
                     QStringLiteral("toggle")}))
            return true;
        break;
    case LinuxBackend::Alsa:
        if (linuxAlsaSet(QStringLiteral("toggle")))
            return true;
        break;
    default:
        break;
    }
    invalidateLinuxBackend();
    return false;
}

int linuxCurrentVolume()
{
    QString output;
    switch (detectLinuxBackend()) {
    case LinuxBackend::Pulse: {
        if (!runTool(QStringLiteral("pactl"),
                     {QStringLiteral("get-sink-volume"), QStringLiteral("@DEFAULT_SINK@")}, &output))
            return -1;
        const QRegularExpression re(QStringLiteral("(\\d+)%"));
        const QRegularExpressionMatch match = re.match(output);
        return match.hasMatch() ? match.captured(1).toInt() : -1;
    }
    case LinuxBackend::WirePlumber: {
        if (!runTool(QStringLiteral("wpctl"),
                     {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@")}, &output))
            return -1;
        const QRegularExpression re(QStringLiteral("Volume:\\s*([0-9]*\\.?[0-9]+)"));
        const QRegularExpressionMatch match = re.match(output);
        return match.hasMatch() ? qRound(match.captured(1).toDouble() * 100.0) : -1;
    }
    case LinuxBackend::Alsa: {
        if (!runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("Master")}, &output)
                && !runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("PCM")}, &output))
            return -1;
        const QRegularExpression re(QStringLiteral("\\[(\\d+)%\\]"));
        const QRegularExpressionMatch match = re.match(output);
        return match.hasMatch() ? match.captured(1).toInt() : -1;
    }
    default:
        return -1;
    }
}

bool linuxIsMuted()
{
    QString output;
    switch (detectLinuxBackend()) {
    case LinuxBackend::Pulse:
        if (!runTool(QStringLiteral("pactl"),
                     {QStringLiteral("get-sink-mute"), QStringLiteral("@DEFAULT_SINK@")}, &output))
            return false;
        return output.contains(QStringLiteral("yes"), Qt::CaseInsensitive);
    case LinuxBackend::WirePlumber:
        if (!runTool(QStringLiteral("wpctl"),
                     {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@")}, &output))
            return false;
        return output.contains(QStringLiteral("MUTED"), Qt::CaseInsensitive);
    case LinuxBackend::Alsa:
        if (!runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("Master")}, &output)
                && !runTool(QStringLiteral("amixer"), {QStringLiteral("sget"), QStringLiteral("PCM")}, &output))
            return false;
        return output.contains(QStringLiteral("[off]"), Qt::CaseInsensitive);
    default:
        return false;
    }
}
#endif // Q_OS_LINUX

#ifdef Q_OS_WIN
// Well-known Core Audio GUIDs. Defining them locally avoids depending on the
// GUID import library, which differs between MSVC and MinGW toolchains.
const CLSID kMMDeviceEnumeratorClsid = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}
};
const IID kIMMDeviceEnumeratorIid = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}
};
const IID kIAudioEndpointVolumeIid = {
    0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}
};

class ComScope
{
public:
    ComScope()
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_initialized = SUCCEEDED(hr);
    }
    ~ComScope()
    {
        if (m_initialized)
            CoUninitialize();
    }

private:
    bool m_initialized = false;
};

IAudioEndpointVolume *acquireEndpointVolume()
{
    IMMDeviceEnumerator *enumerator = nullptr;
    HRESULT hr = CoCreateInstance(kMMDeviceEnumeratorClsid, nullptr, CLSCTX_ALL,
                                  kIMMDeviceEnumeratorIid,
                                  reinterpret_cast<void **>(&enumerator));
    if (FAILED(hr) || !enumerator)
        return nullptr;

    IMMDevice *device = nullptr;
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    enumerator->Release();
    if (FAILED(hr) || !device)
        return nullptr;

    IAudioEndpointVolume *endpoint = nullptr;
    hr = device->Activate(kIAudioEndpointVolumeIid, CLSCTX_ALL, nullptr,
                          reinterpret_cast<void **>(&endpoint));
    device->Release();
    if (FAILED(hr) || !endpoint)
        return nullptr;
    return endpoint;
}

bool windowsAdjustVolume(bool increase)
{
    ComScope com;
    IAudioEndpointVolume *endpoint = acquireEndpointVolume();
    if (!endpoint)
        return false;

    float level = 0.0f;
    bool ok = false;
    if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level))) {
        const float step = static_cast<float>(volumeStepPercent / 100.0);
        level = increase ? qMin(1.0f, level + step) : qMax(0.0f, level - step);
        ok = SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(level, nullptr));
    }
    endpoint->Release();
    return ok;
}

bool windowsSetMuted(bool muted)
{
    ComScope com;
    IAudioEndpointVolume *endpoint = acquireEndpointVolume();
    if (!endpoint)
        return false;

    const bool ok = SUCCEEDED(endpoint->SetMute(muted ? TRUE : FALSE, nullptr));
    endpoint->Release();
    return ok;
}

bool windowsToggleMute()
{
    ComScope com;
    IAudioEndpointVolume *endpoint = acquireEndpointVolume();
    if (!endpoint)
        return false;

    BOOL muted = FALSE;
    bool ok = false;
    if (SUCCEEDED(endpoint->GetMute(&muted)))
        ok = SUCCEEDED(endpoint->SetMute(muted ? FALSE : TRUE, nullptr));
    endpoint->Release();
    return ok;
}

int windowsCurrentVolume()
{
    ComScope com;
    IAudioEndpointVolume *endpoint = acquireEndpointVolume();
    if (!endpoint)
        return -1;

    float level = 0.0f;
    int result = -1;
    if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)))
        result = qRound(level * 100.0f);
    endpoint->Release();
    return result;
}

bool windowsIsMuted()
{
    ComScope com;
    IAudioEndpointVolume *endpoint = acquireEndpointVolume();
    if (!endpoint)
        return false;

    BOOL muted = FALSE;
    bool result = false;
    if (SUCCEEDED(endpoint->GetMute(&muted)))
        result = muted == TRUE;
    endpoint->Release();
    return result;
}
#endif // Q_OS_WIN

} // namespace

AudioControl::AudioControl(QObject *parent)
    : QObject{parent}
{
}

bool AudioControl::isSupported()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    return true;
#else
    return false;
#endif
}

bool AudioControl::increaseVolume()
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return false;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeInt("increaseVolume", context) >= 0;
#elif defined(Q_OS_LINUX)
    return linuxAdjustVolume(true);
#elif defined(Q_OS_WIN)
    return windowsAdjustVolume(true);
#else
    return false;
#endif
}

bool AudioControl::decreaseVolume()
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return false;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeInt("decreaseVolume", context) >= 0;
#elif defined(Q_OS_LINUX)
    return linuxAdjustVolume(false);
#elif defined(Q_OS_WIN)
    return windowsAdjustVolume(false);
#else
    return false;
#endif
}

bool AudioControl::setMuted(bool muted)
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return false;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeBool("setMuted", context, muted, true);
#elif defined(Q_OS_LINUX)
    return linuxSetMuted(muted);
#elif defined(Q_OS_WIN)
    return windowsSetMuted(muted);
#else
    Q_UNUSED(muted);
    return false;
#endif
}

bool AudioControl::toggleMute()
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return false;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeBool("toggleMute", context, false, false);
#elif defined(Q_OS_LINUX)
    return linuxToggleMute();
#elif defined(Q_OS_WIN)
    return windowsToggleMute();
#else
    return false;
#endif
}

int AudioControl::currentVolume() const
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return -1;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeInt("getVolume", context);
#elif defined(Q_OS_LINUX)
    return linuxCurrentVolume();
#elif defined(Q_OS_WIN)
    return windowsCurrentVolume();
#else
    return -1;
#endif
}

bool AudioControl::isMuted() const
{
#ifdef Q_OS_ANDROID
    if (!hasAndroidContext())
        return false;

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return callBridgeBool("isMuted", context, false, false);
#elif defined(Q_OS_LINUX)
    return linuxIsMuted();
#elif defined(Q_OS_WIN)
    return windowsIsMuted();
#else
    return false;
#endif
}
