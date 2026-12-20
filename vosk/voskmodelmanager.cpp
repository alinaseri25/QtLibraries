#include "voskmodelmanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>
#include <QUrl>

#include <QtCore/private/qzipreader_p.h>

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#include <QJniObject>
#endif

namespace {

constexpr auto bridgeClass = "ir/feyzi/localServer/ModelImportBridge";
constexpr auto settingsKey = "voice/modelPath";

QString cleanAbsolutePath(const QString &path)
{
    if (path.isEmpty())
        return {};
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString findModelRoot(const QString &directory, int depth = 0)
{
    if (VoskModelManager::isValidModelDirectory(directory))
        return cleanAbsolutePath(directory);
    if (depth >= 3)
        return {};

    const QDir dir(directory);
    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (entry.fileName() == QStringLiteral("__MACOSX"))
            continue;
        const QString found = findModelRoot(entry.absoluteFilePath(), depth + 1);
        if (!found.isEmpty())
            return found;
    }
    return {};
}

bool copyDirectoryRecursively(const QString &source, const QString &destination)
{
    const QDir sourceDir(source);
    if (!sourceDir.exists())
        return false;
    if (!QDir().mkpath(destination))
        return false;

    const QFileInfoList entries = sourceDir.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
        QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (entry.isSymLink())
            continue;

        const QString target = QDir(destination).filePath(entry.fileName());
        if (entry.isDir()) {
            if (!copyDirectoryRecursively(entry.absoluteFilePath(), target))
                return false;
        } else if (entry.isFile()) {
            if (QFileInfo::exists(target) && !QFile::remove(target))
                return false;
            if (!QFile::copy(entry.absoluteFilePath(), target))
                return false;
        }
    }
    return true;
}

QString uniqueDestination(const QString &modelsRoot, const QString &folderName)
{
    QString cleanName = folderName.trimmed();
    cleanName.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")),
                      QStringLiteral("_"));
    if (cleanName.isEmpty())
        cleanName = QStringLiteral("vosk-model");

    QString candidate = QDir(modelsRoot).filePath(cleanName);
    int suffix = 2;
    while (QFileInfo::exists(candidate)) {
        candidate = QDir(modelsRoot).filePath(
            cleanName + QStringLiteral("-") + QString::number(suffix++));
    }
    return candidate;
}

QVariantList scanModels(const QString &modelsRoot,
                        const QStringList &bundledCandidates)
{
    QVariantList result;
    QStringList seen;

    const auto addModel = [&](const QString &path, bool bundled) {
        if (!VoskModelManager::isValidModelDirectory(path))
            return;
        const QString absolute = cleanAbsolutePath(path);
        if (absolute.isEmpty() || seen.contains(absolute))
            return;
        seen.append(absolute);

        QVariantMap entry;
        entry.insert(QStringLiteral("name"), QFileInfo(absolute).fileName());
        entry.insert(QStringLiteral("path"), absolute);
        entry.insert(QStringLiteral("bundled"), bundled);
        result.append(entry);
    };

    for (const QString &candidate : bundledCandidates)
        addModel(candidate, true);

    const QDir root(modelsRoot);
    if (root.exists()) {
        const QFileInfoList entries = root.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &entry : entries) {
            if (entry.fileName().startsWith(QStringLiteral(".import-")))
                continue;
            addModel(entry.absoluteFilePath(), false);
        }
    }
    return result;
}

bool extractZip(const QString &zipPath, const QString &destination,
                QString *error)
{
    QFile file(zipPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = VoskModelManager::tr("Could not open the model archive.");
        return false;
    }

    QZipReader reader(&file);
    if (!reader.isReadable()) {
        if (error)
            *error = VoskModelManager::tr("The selected file is not a valid ZIP archive.");
        return false;
    }

    const QList<QZipReader::FileInfo> entries = reader.fileInfoList();
    for (const QZipReader::FileInfo &entry : entries) {
        if (entry.isSymLink) {
            if (error)
                *error = VoskModelManager::tr("The model archive contains an unsupported link.");
            return false;
        }

        const QString path = entry.filePath;
        if (path.isEmpty() || QDir::isAbsolutePath(path)) {
            if (error)
                *error = VoskModelManager::tr("The model archive contains an invalid path.");
            return false;
        }

        const QString clean = QDir::cleanPath(path);
        if (clean == QStringLiteral("..")
                || clean.startsWith(QStringLiteral("../"))
                || clean.contains(QStringLiteral("/../"))) {
            if (error)
                *error = VoskModelManager::tr("The model archive contains an invalid path.");
            return false;
        }
    }

    if (!reader.extractAll(destination)) {
        if (error)
            *error = VoskModelManager::tr("Could not extract the model archive.");
        return false;
    }
    return true;
}

QString importDirectory(const QString &sourceDirectory,
                        const QString &modelsRoot, QString *error)
{
    const QString modelRoot = findModelRoot(sourceDirectory);
    if (modelRoot.isEmpty()) {
        if (error)
            *error = VoskModelManager::tr("The selected folder is not a valid Vosk model.");
        return {};
    }

    if (cleanAbsolutePath(QFileInfo(modelRoot).absolutePath())
            == cleanAbsolutePath(modelsRoot)) {
        return modelRoot;
    }

    const QString destination = uniqueDestination(
        modelsRoot, QFileInfo(modelRoot).fileName());
    if (!copyDirectoryRecursively(modelRoot, destination)) {
        QDir(destination).removeRecursively();
        if (error)
            *error = VoskModelManager::tr("Could not copy the speech model.");
        return {};
    }
    return destination;
}

QString importZip(const QString &zipPath, const QString &modelsRoot,
                  QString *error)
{
    const QString tempDirectory = QDir(modelsRoot).filePath(
        QStringLiteral(".import-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QDir().mkpath(tempDirectory)) {
        if (error)
            *error = VoskModelManager::tr("Could not create the model import directory.");
        return {};
    }

    if (!extractZip(zipPath, tempDirectory, error)) {
        QDir(tempDirectory).removeRecursively();
        return {};
    }

    const QString modelRoot = findModelRoot(tempDirectory);
    if (modelRoot.isEmpty()) {
        QDir(tempDirectory).removeRecursively();
        if (error)
            *error = VoskModelManager::tr("The archive does not contain a valid Vosk model.");
        return {};
    }

    const QString destination = uniqueDestination(
        modelsRoot, QFileInfo(modelRoot).fileName());
    bool moved = QDir().rename(modelRoot, destination);
    if (!moved) {
        moved = copyDirectoryRecursively(modelRoot, destination);
        if (moved)
            QDir(modelRoot).removeRecursively();
    }
    QDir(tempDirectory).removeRecursively();

    if (!moved) {
        QDir(destination).removeRecursively();
        if (error)
            *error = VoskModelManager::tr("Could not install the speech model.");
        return {};
    }
    return destination;
}

QString copyAndroidContentToCache(const QString &uri)
{
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return {};

    const QJniObject jUri = QJniObject::fromString(uri);
    const QJniObject result = QJniObject::callStaticObjectMethod(
        bridgeClass,
        "copyContentToCache",
        "(Landroid/content/Context;Ljava/lang/String;)Ljava/lang/String;",
        context.object(),
        jUri.object<jstring>());
    return result.isValid() ? result.toString() : QString();
#else
    Q_UNUSED(uri);
    return {};
#endif
}

QString importModelSource(const QString &source, const QString &modelsRoot,
                          QString *error)
{
    if (!QDir().mkpath(modelsRoot)) {
        if (error)
            *error = VoskModelManager::tr("Could not create the speech model directory.");
        return {};
    }

    const QUrl url(source);
    QString localPath;
    bool temporaryContentFile = false;

    if (url.scheme() == QStringLiteral("content")) {
        localPath = copyAndroidContentToCache(source);
        temporaryContentFile = true;
        if (localPath.isEmpty()) {
            if (error)
                *error = VoskModelManager::tr("Could not read the selected model file.");
            return {};
        }
    } else if (url.isLocalFile()) {
        localPath = url.toLocalFile();
    } else if (url.scheme().isEmpty()) {
        localPath = source;
    } else {
        if (error)
            *error = VoskModelManager::tr("Unsupported model source.");
        return {};
    }

    const QFileInfo info(localPath);
    QString imported;
    if (!info.exists()) {
        if (error)
            *error = VoskModelManager::tr("The selected model path does not exist.");
    } else if (info.isDir()) {
        imported = importDirectory(localPath, modelsRoot, error);
    } else if (info.suffix().compare(QStringLiteral("zip"),
                                     Qt::CaseInsensitive) == 0) {
        imported = importZip(localPath, modelsRoot, error);
    } else if (error) {
        *error = VoskModelManager::tr("Select a Vosk model ZIP archive or folder.");
    }

    if (temporaryContentFile)
        QFile::remove(localPath);
    return imported;
}

} // namespace

VoskModelManager::VoskModelManager(QObject *parent)
    : QObject(parent)
{
    QString dataDirectory =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dataDirectory.isEmpty())
        dataDirectory = QDir::homePath() + QStringLiteral("/.feyzi-bms");
    m_modelsRoot = QDir(dataDirectory).filePath(QStringLiteral("vosk-models"));

    const QDir applicationDir(QCoreApplication::applicationDirPath());
    m_bundledCandidates << applicationDir.filePath(
                               QStringLiteral("vosk-model-small-fa-0.5"))
                        << QDir(QDir::currentPath()).filePath(
                               QStringLiteral("vosk-model-small-fa-0.5"));

    m_selectedModel = QSettings().value(settingsKey).toString();
    refresh();
}

QString VoskModelManager::selectedModelName() const
{
    return m_selectedModel.isEmpty()
        ? QString()
        : QFileInfo(m_selectedModel).fileName();
}

bool VoskModelManager::isValidModelDirectory(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QDir dir(path);
    return dir.exists()
        && dir.exists(QStringLiteral("am"))
        && dir.exists(QStringLiteral("conf"));
}

void VoskModelManager::refresh()
{
    if (m_loading)
        return;

    setLoading(true);
    const QString root = m_modelsRoot;
    const QStringList bundled = m_bundledCandidates;
    const QPointer<VoskModelManager> self(this);

    QThreadPool::globalInstance()->start([self, root, bundled]() {
        const QVariantList models = scanModels(root, bundled);
        if (!self)
            return;
        QMetaObject::invokeMethod(self.data(), [self, models]() {
            if (self)
                self->applyModels(models);
        }, Qt::QueuedConnection);
    });
}

void VoskModelManager::selectModel(const QString &path)
{
    const QString selected = cleanAbsolutePath(path);
    if (!isValidModelDirectory(selected)) {
        emit errorOccurred(
            tr("The selected folder is not a valid Vosk model."));
        return;
    }
    if (selected == m_selectedModel)
        return;

    m_selectedModel = selected;
    persistSelectedModel();
    emit selectedModelChanged();
}

void VoskModelManager::importModel(const QString &source)
{
    if (m_loading) {
        emit errorOccurred(tr("Another model operation is already running."));
        return;
    }
    if (source.trimmed().isEmpty()) {
        emit errorOccurred(tr("No model file was selected."));
        return;
    }

    setLoading(true);
    const QString root = m_modelsRoot;
    const QStringList bundled = m_bundledCandidates;
    const QString input = source.trimmed();
    const QPointer<VoskModelManager> self(this);

    QThreadPool::globalInstance()->start([self, root, bundled, input]() {
        QString error;
        const QString importedPath = importModelSource(input, root, &error);
        const QVariantList models = importedPath.isEmpty()
            ? QVariantList()
            : scanModels(root, bundled);

        if (!self)
            return;
        QMetaObject::invokeMethod(self.data(),
                                  [self, importedPath, models, error]() {
            if (!self)
                return;

            if (importedPath.isEmpty()) {
                self->setLoading(false);
                emit self->errorOccurred(
                    error.isEmpty()
                        ? tr("Could not import the speech model.")
                        : error);
                return;
            }

            self->m_models = models;
            self->m_selectedModel = importedPath;
            self->persistSelectedModel();
            emit self->modelsChanged();
            emit self->selectedModelChanged();
            emit self->modelImported(importedPath);
            self->setLoading(false);
        }, Qt::QueuedConnection);
    });
}

void VoskModelManager::applyModels(const QVariantList &models)
{
    m_models = models;

    bool selectedFound = false;
    for (const QVariant &value : m_models) {
        if (value.toMap().value(QStringLiteral("path")).toString()
                == m_selectedModel) {
            selectedFound = true;
            break;
        }
    }

    const QString previous = m_selectedModel;
    if (!selectedFound) {
        m_selectedModel = chooseDefaultModel(m_models);
        if (!m_selectedModel.isEmpty())
            persistSelectedModel();
    }

    emit modelsChanged();
    if (m_selectedModel != previous || !m_selectedModel.isEmpty())
        emit selectedModelChanged();
    setLoading(false);
}

void VoskModelManager::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

QString VoskModelManager::chooseDefaultModel(const QVariantList &models) const
{
    if (models.isEmpty())
        return {};
    for (const QVariant &value : models) {
        const QVariantMap entry = value.toMap();
        if (entry.value(QStringLiteral("bundled")).toBool())
            return entry.value(QStringLiteral("path")).toString();
    }
    return models.first().toMap().value(QStringLiteral("path")).toString();
}

void VoskModelManager::persistSelectedModel()
{
    QSettings settings;
    settings.setValue(settingsKey, m_selectedModel);
    settings.sync();
}
