#include "audiocontrol.h"

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace {

constexpr auto bridgeClass = "ir/feyzi/localServer/AudioControlBridge";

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

} // namespace

AudioControl::AudioControl(QObject *parent)
    : QObject{parent}
{
}

bool AudioControl::isSupported()
{
#ifdef Q_OS_ANDROID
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
#else
    return false;
#endif
}
