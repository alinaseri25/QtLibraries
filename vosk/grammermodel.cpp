#include "grammermodel.h"

#include <QFile>

GrammerModel::GrammerModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int GrammerModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_items.size();
}

QVariant GrammerModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return {};

    const Item &item = m_items.at(index.row());
    switch (role) {
    case DateTimeRole:
        return item.dateTime;
    case StringValueRole:
        return item.value;
    case Qt::DisplayRole:
        return item.value;
    default:
        return {};
    }
}

QHash<int, QByteArray> GrammerModel::roleNames() const
{
    return {
        { DateTimeRole,    "dateTime"    },
        { StringValueRole, "stringValue" }
    };
}

int GrammerModel::count() const
{
    return m_items.size();
}

bool GrammerModel::isEmpty() const
{
    return m_items.isEmpty();
}

bool GrammerModel::addItem(const QString &dateTime, const QString &value)
{
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty())
        return false;

    if (contains(trimmed))
        return false;

    beginInsertRows(QModelIndex(), m_items.size(), m_items.size());
    m_items.append({ dateTime, trimmed });
    endInsertRows();
    emit countChanged();
    return true;
}

void GrammerModel::removeItem(int row)
{
    if (row < 0 || row >= m_items.size())
        return;

    beginRemoveRows(QModelIndex(), row, row);
    m_items.removeAt(row);
    endRemoveRows();
    emit countChanged();
}

void GrammerModel::clear()
{
    if (m_items.isEmpty())
        return;

    beginResetModel();
    m_items.clear();
    endResetModel();
    emit countChanged();
}

bool GrammerModel::contains(const QString &value) const
{
    return indexOf(value) >= 0;
}

int GrammerModel::indexOf(const QString &value) const
{
    const QString trimmed = value.trimmed();
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).value.compare(trimmed, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

QStringList GrammerModel::toList() const
{
    QStringList result;
    result.reserve(m_items.size());
    for (const Item &item : m_items) {
        if (!item.value.trimmed().isEmpty())
            result.append(item.value);
    }
    return result;
}

QString GrammerModel::toJson() const
{
    QJsonArray arr;
    for (const Item &item : m_items) {
        QJsonObject obj;
        obj["dateTime"]    = item.dateTime;
        obj["stringValue"] = item.value;
        arr.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void GrammerModel::loadFromJson(const QByteArray &jsonData)
{
    loadFromJson(QJsonDocument::fromJson(jsonData));
}

void GrammerModel::loadFromJson(const QJsonDocument &jsonDoc)
{
    const QJsonArray arr = jsonDoc.array();

    beginResetModel();
    m_items.clear();
    for (const QJsonValue &val : arr) {
        const QJsonObject obj = val.toObject();
        const QString value = obj["stringValue"].toString().trimmed();
        if (value.isEmpty())
            continue;
        m_items.append({ obj["dateTime"].toString(), value });
    }
    endResetModel();
    emit countChanged();
}

bool GrammerModel::saveToFile(const QString &filePath) const
{
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(toJson().toUtf8());
    return true;
}

bool GrammerModel::loadFromFile(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    loadFromJson(file.readAll());
    return true;
}
