#include "audiocontrol.h"

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#include <QJniObject>
#endif

namespace {

constexpr auto bridgeClass = "ir/feyzi/localServer/AudioControlBridge";

#ifdef Q_OS_ANDROID
bool hasAndroidContext()
{
    return QNativeInterface::QAndroidApplication::context().isValid();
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
    const jint volume = QJniObject::callStaticMethod<jint>(
        bridgeClass,
        "increaseVolume",
        "(Landroid/content/Context;)I",
        context.object());
    return volume >= 0;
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
    const jint volume = QJniObject::callStaticMethod<jint>(
        bridgeClass,
        "decreaseVolume",
        "(Landroid/content/Context;)I",
        context.object());
    return volume >= 0;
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
    return QJniObject::callStaticMethod<jboolean>(
        bridgeClass,
        "setMuted",
        "(Landroid/content/Context;Z)Z",
        context.object(),
        static_cast<jboolean>(muted));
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
    return QJniObject::callStaticMethod<jboolean>(
        bridgeClass,
        "toggleMute",
        "(Landroid/content/Context;)Z",
        context.object());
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
    return QJniObject::callStaticMethod<jint>(
        bridgeClass,
        "getVolume",
        "(Landroid/content/Context;)I",
        context.object());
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
    return QJniObject::callStaticMethod<jboolean>(
        bridgeClass,
        "isMuted",
        "(Landroid/content/Context;)Z",
        context.object());
#else
    return false;
#endif
}
