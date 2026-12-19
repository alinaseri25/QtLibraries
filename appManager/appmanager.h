#ifndef APPMANAGER_H
#define APPMANAGER_H

#include <QObject>
#include <QVariantList>
#include <QString>

/*!
 * \brief The AppManager class
 * \details
 * Backend helper that lists installed Android applications, launches them,
 * requests their uninstallation, and opens the Android system settings.
 *
 * All Android-specific work is performed through the Kotlin bridge
 * `ir.feyzi.localServer.AppManagerBridge`. The application list is queried on
 * a background thread so the QML UI never blocks while the package manager is
 * scanned. On non-Android platforms the class reports itself as unsupported
 * and returns an empty list.
 */
class AppManager : public QObject
{
    Q_OBJECT

    /*! \brief Installed launchable applications as a list of maps
        (package, label, icon). */
    Q_PROPERTY(QVariantList apps READ apps NOTIFY appsChanged)

    /*! \brief True while the installed application list is being queried. */
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)

public:
    /*!
     * \brief Creates the application manager.
     * \param parent Optional QObject parent.
     */
    explicit AppManager(QObject *parent = nullptr);

    /*! \brief Returns the most recently loaded application list. */
    QVariantList apps() const;

    /*! \brief Returns true while a background query is running. */
    bool loading() const;

    /*! \brief Returns true when the platform supports application management. */
    static bool isSupported();

    /*!
     * \brief Starts an asynchronous scan of installed launchable applications.
     *
     * The scan runs on a worker thread and emits appsChanged() when finished.
     * Calling this while a scan is already running has no effect.
     */
    Q_INVOKABLE void refresh();

    /*!
     * \brief Launches the application with the given package name.
     * \param packageName Android package name of the application.
     */
    Q_INVOKABLE void launch(const QString &packageName);

    /*!
     * \brief Opens the system uninstall confirmation for the given package.
     * \param packageName Android package name of the application.
     */
    Q_INVOKABLE void uninstall(const QString &packageName);

    /*! \brief Opens the Android system settings screen. */
    Q_INVOKABLE void openSystemSettings();

    /*! \brief Applies a freshly scanned application list (internal). */
    void applyApps(const QVariantList &apps);

signals:
    /*! \brief Emitted when the installed application list changes. */
    void appsChanged();

    /*! \brief Emitted when the loading state changes. */
    void loadingChanged();

    /*! \brief Emitted when an application action or scan fails. */
    void errorOccurred(const QString &message);

    /*! \brief Emitted after a launch/uninstall request is dispatched. */
    void actionFinished(const QString &packageName, const QString &action, bool success);

private:
    void setLoading(bool loading);

    QVariantList m_apps;
    bool m_loading = false;
    bool m_hasLoaded = false;
};

#endif // APPMANAGER_H
