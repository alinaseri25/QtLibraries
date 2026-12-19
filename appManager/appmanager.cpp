#include "appmanager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QGuiApplication>
#include <QJniObject>
#endif

namespace {

constexpr auto bridgeClass = "ir/feyzi/localServer/AppManagerBridge";

QVariantList parseAppsJson(const QString &json)
{
    QVariantList result;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray())
        return result;

    const QJsonArray array = document.array();
    result.reserve(array.size());
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        const QString packageName = object.value(QStringLiteral("package")).toString();
        if (packageName.isEmpty())
            continue;

        QVariantMap entry;
        entry.insert(QStringLiteral("package"), packageName);
        entry.insert(QStringLiteral("label"),
                     object.value(QStringLiteral("label")).toString(packageName));
        const QString iconPath = object.value(QStringLiteral("icon")).toString();
        entry.insert(QStringLiteral("icon"),
                     iconPath.isEmpty() ? QString()
                                        : QUrl::fromLocalFile(iconPath).toString());
        result.append(entry);
    }
    return result;
}

QVariantList queryInstalledApps()
{
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return {};

    const QJniObject json = QJniObject::callStaticObjectMethod(
        bridgeClass,
        "listInstalledApps",
        "(Landroid/content/Context;)Ljava/lang/String;",
        context.object());
    if (!json.isValid())
        return {};
    return parseAppsJson(json.toString());
#else
    return {};
#endif
}

bool callPackageAction(const char *method, const QString &packageName)
{
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return false;

    const QJniObject jPackage = QJniObject::fromString(packageName);
    return QJniObject::callStaticMethod<jboolean>(
        bridgeClass,
        method,
        "(Landroid/content/Context;Ljava/lang/String;)Z",
        context.object(),
        jPackage.object<jstring>());
#else
    Q_UNUSED(method);
    Q_UNUSED(packageName);
    return false;
#endif
}

bool callOpenSettings()
{
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return false;

    return QJniObject::callStaticMethod<jboolean>(
        bridgeClass,
        "openSystemSettings",
        "(Landroid/content/Context;)Z",
        context.object());
#else
    return false;
#endif
}

} // namespace

AppManager::AppManager(QObject *parent)
    : QObject{parent}
{
#ifdef Q_OS_ANDROID
    // Refresh the list whenever the panel returns to the foreground, for
    // example after launching an app or completing an uninstall.
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive && m_hasLoaded && !m_loading)
                refresh();
        });
    }
#endif
}

QVariantList AppManager::apps() const
{
    return m_apps;
}

bool AppManager::loading() const
{
    return m_loading;
}

bool AppManager::isSupported()
{
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

void AppManager::refresh()
{
    if (m_loading)
        return;
    setLoading(true);

    const QPointer<AppManager> self(this);
    QThreadPool::globalInstance()->start([self]() {
        const QVariantList apps = queryInstalledApps();
        if (!self)
            return;
        QMetaObject::invokeMethod(self.data(), [self, apps]() {
            if (self)
                self->applyApps(apps);
        }, Qt::QueuedConnection);
    });
}

void AppManager::applyApps(const QVariantList &apps)
{
    m_apps = apps;
    m_hasLoaded = true;
    emit appsChanged();
    setLoading(false);
}

void AppManager::launch(const QString &packageName)
{
    if (packageName.isEmpty())
        return;
    const bool ok = callPackageAction("launchApp", packageName);
    emit actionFinished(packageName, QStringLiteral("launch"), ok);
    if (!ok)
        emit errorOccurred(tr("Could not open the application."));
}

void AppManager::uninstall(const QString &packageName)
{
    if (packageName.isEmpty())
        return;
    const bool ok = callPackageAction("uninstallApp", packageName);
    emit actionFinished(packageName, QStringLiteral("uninstall"), ok);
    if (!ok)
        emit errorOccurred(tr("Could not start the uninstall request."));
}

void AppManager::openSystemSettings()
{
    if (!callOpenSettings())
        emit errorOccurred(tr("Could not open Android settings."));
}

void AppManager::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}
