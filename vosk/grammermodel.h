#ifndef GRAMMERMODEL_H
#define GRAMMERMODEL_H

/*
 * GrammerModel
 * ------------
 * A small, reusable QAbstractListModel for storing a list of words/phrases
 * (a "dictionary") together with a timestamp for each entry.
 *
 * It has no dependency on any specific project and only requires QtCore.
 *
 * QML usage:
 *   ListView {
 *       model: grammerModel
 *       delegate: Text { text: stringValue + "  " + dateTime }
 *   }
 *
 *   grammerModel.addItem("2025/01/01 12:00:00", "روشن")
 *   grammerModel.removeItem(index)
 *   grammerModel.clear()
 *   console.log(grammerModel.count)
 *
 * C++ usage:
 *   GrammerModel model;
 *   model.addItem(QDateTime::currentDateTime().toString(), "روشن");
 *   QStringList words = model.toList();   // ["روشن"]
 *   QString json = model.toJson();
 */

#include <QAbstractListModel>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

class GrammerModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        DateTimeRole = Qt::UserRole + 1,
        StringValueRole
    };
    Q_ENUM(Roles)

    explicit GrammerModel(QObject *parent = nullptr);

    // QAbstractListModel
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const;
    bool isEmpty() const;

    // Add a new entry. Empty values and duplicates are ignored.
    // Returns true if the entry was added.
    Q_INVOKABLE bool addItem(const QString &dateTime, const QString &value);

    // Remove the entry at the given row.
    Q_INVOKABLE void removeItem(int row);

    // Remove all entries.
    Q_INVOKABLE void clear();

    // True if an entry with the same value already exists (case-insensitive).
    Q_INVOKABLE bool contains(const QString &value) const;

    // Index of the first entry matching value, or -1.
    Q_INVOKABLE int indexOf(const QString &value) const;

    // All non-empty values in order. Suitable for passing to Vosk grammar.
    QStringList toList() const;

    // JSON (de)serialization. Format: [{"dateTime": "...", "stringValue": "..."}]
    QString toJson() const;
    void loadFromJson(const QByteArray &jsonData);
    void loadFromJson(const QJsonDocument &jsonDoc);

    // File helpers (UTF-8 JSON).
    bool saveToFile(const QString &filePath) const;
    bool loadFromFile(const QString &filePath);

signals:
    void countChanged();

private:
    struct Item {
        QString dateTime;
        QString value;
    };

    QList<Item> m_items;
};

#endif // GRAMMERMODEL_H
