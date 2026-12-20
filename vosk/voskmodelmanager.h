#ifndef VOSKMODELMANAGER_H
#define VOSKMODELMANAGER_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

/*!
 * \brief Manages Vosk speech model folders.
 * \details
 * Scans the application model directory and bundled model locations, lets the
 * user select a model, and imports new models from ZIP archives or folders.
 * Scanning, ZIP extraction and copying run on the global thread pool so the
 * QML UI stays responsive.
 */
class VoskModelManager : public QObject
{
    Q_OBJECT

    /*! \brief Available models as maps containing name, path and bundled. */
    Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged)

    /*! \brief Absolute path of the model currently selected for recognition. */
    Q_PROPERTY(QString selectedModel READ selectedModel NOTIFY selectedModelChanged)

    /*! \brief Folder name of the selected model. */
    Q_PROPERTY(QString selectedModelName READ selectedModelName NOTIFY selectedModelChanged)

    /*! \brief True while scanning or importing a model. */
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)

    /*! \brief Directory where imported models are stored. */
    Q_PROPERTY(QString modelsDirectory READ modelsDirectory CONSTANT)

public:
    explicit VoskModelManager(QObject *parent = nullptr);

    QVariantList models() const { return m_models; }
    QString selectedModel() const { return m_selectedModel; }
    QString selectedModelName() const;
    bool loading() const { return m_loading; }
    QString modelsDirectory() const { return m_modelsRoot; }

    /*! \brief Rescans available model folders on a background thread. */
    Q_INVOKABLE void refresh();

    /*! \brief Selects an existing model folder and persists the choice. */
    Q_INVOKABLE void selectModel(const QString &path);

    /*! \brief Imports a model from a ZIP file, folder path or content URI. */
    Q_INVOKABLE void importModel(const QString &source);

    /*! \brief Returns true when the folder has a Vosk model layout. */
    static bool isValidModelDirectory(const QString &path);

signals:
    void modelsChanged();
    void selectedModelChanged();
    void loadingChanged();
    void errorOccurred(const QString &message);
    void modelImported(const QString &path);

private:
    void applyModels(const QVariantList &models);
    void setLoading(bool loading);
    QString chooseDefaultModel(const QVariantList &models) const;
    void persistSelectedModel();

    QVariantList m_models;
    QString m_modelsRoot;
    QStringList m_bundledCandidates;
    QString m_selectedModel;
    bool m_loading = false;
};

#endif // VOSKMODELMANAGER_H
