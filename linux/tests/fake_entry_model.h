// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

// A small in-memory tree model for tests. It mirrors the shape the proxy needs
// from QFileSystemModel (names, directory flags, inserts and removals) without
// touching any file on disk, so no user data is involved.

#include <QAbstractItemModel>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <vector>

#include <memory>

class FakeEntryModel : public QAbstractItemModel {
public:
    struct Node {
        QString name;
        bool directory = false;
        Node *parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;
    };

    explicit FakeEntryModel(QObject *parent = nullptr) : QAbstractItemModel(parent)
    {
        m_root = std::make_unique<Node>();
        m_root->name = QStringLiteral("<root>");
    }

    ~FakeEntryModel() override = default;

    // Builds the whole tree at once. The model is reset, so any view using it
    // must treat this as a fresh model.
    void setTree(const QStringList &names, const QVector<bool> &directories)
    {
        beginResetModel();
        m_root = std::make_unique<Node>();
        m_root->name = QStringLiteral("<root>");
        appendChildren(m_root.get(), names, directories);
        endResetModel();
    }

    void addChild(const QModelIndex &parentIndex, const QString &name, bool directory)
    {
        Node *parent = nodeFromIndex(parentIndex);
        const int row = static_cast<int>(parent->children.size());
        beginInsertRows(parentIndex, row, row);
        auto child = std::make_unique<Node>();
        child->name = name;
        child->directory = directory;
        child->parent = parent;
        parent->children.push_back(std::move(child));
        endInsertRows();
    }

    void removeRow(const QModelIndex &index)
    {
        if (!index.isValid())
            return;
        Node *node = nodeFromIndex(index);
        Node *parent = node->parent;
        const int row = index.row();
        beginRemoveRows(index.parent(), row, row);
        parent->children.erase(parent->children.begin() + row);
        endRemoveRows();
    }

    void rename(const QModelIndex &index, const QString &name)
    {
        Node *node = nodeFromIndex(index);
        node->name = name;
        const QModelIndex changed = this->index(index.row(), 0, index.parent());
        emit dataChanged(changed, changed, {Qt::DisplayRole, Qt::EditRole});
    }

    // QFileSystemModel reports external changes through layoutChanged after it
    // reorders its internal rows. This helper reorders children to prove the
    // proxy copes with a mutated source row order.
    void reverseChildren(const QModelIndex &parentIndex)
    {
        Node *parent = nodeFromIndex(parentIndex);
        if (parent->children.size() < 2)
            return;
        emit layoutAboutToBeChanged();
        std::reverse(parent->children.begin(), parent->children.end());
        emit layoutChanged();
    }

    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override
    {
        if (column < 0 || column >= columnCount(parent))
            return QModelIndex();
        Node *parentNode = nodeFromIndex(parent);
        if (row < 0 || row >= static_cast<int>(parentNode->children.size()))
            return QModelIndex();
        return createIndex(row, column, parentNode->children.at(row).get());
    }

    QModelIndex parent(const QModelIndex &child) const override
    {
        if (!child.isValid())
            return QModelIndex();
        Node *node = nodeFromIndex(child);
        Node *parentNode = node->parent;
        if (!parentNode || parentNode == m_root.get())
            return QModelIndex();
        Node *grandParent = parentNode->parent;
        const int row = rowOf(parentNode, grandParent);
        return createIndex(row, 0, parentNode);
    }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override
    {
        if (parent.column() > 0)
            return 0;
        return static_cast<int>(nodeFromIndex(parent)->children.size());
    }

    int columnCount(const QModelIndex &parent = QModelIndex()) const override
    {
        Q_UNUSED(parent);
        return 4;
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid())
            return QVariant();
        const Node *node = nodeFromIndex(index);
        if (role == Qt::DisplayRole || role == Qt::EditRole) {
            if (index.column() == 0)
                return node->name;
            return QStringLiteral("%1-%2").arg(node->name).arg(index.column());
        }
        return QVariant();
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        if (!index.isValid())
            return Qt::NoItemFlags;
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    }

    bool setData(const QModelIndex &index, const QVariant &value, int role) override
    {
        if (!index.isValid() || role != Qt::EditRole || index.column() != 0)
            return false;
        rename(index, value.toString());
        return true;
    }

    QString nameAt(const QModelIndex &index) const
    {
        return index.isValid() ? nodeFromIndex(index)->name : QString();
    }

    bool directoryAt(const QModelIndex &index) const
    {
        return index.isValid() && nodeFromIndex(index)->directory;
    }

    QStringList childNames(const QModelIndex &parentIndex = QModelIndex()) const
    {
        QStringList names;
        for (const auto &child : nodeFromIndex(parentIndex)->children)
            names.append(child->name);
        return names;
    }

private:
    void appendChildren(Node *parent, const QStringList &names, const QVector<bool> &directories)
    {
        for (int i = 0; i < names.size(); ++i) {
            auto child = std::make_unique<Node>();
            child->name = names.at(i);
            child->directory = i < directories.size() ? directories.at(i) : false;
            child->parent = parent;
            parent->children.push_back(std::move(child));
        }
    }

    Node *nodeFromIndex(const QModelIndex &index) const
    {
        if (!index.isValid())
            return m_root.get();
        return static_cast<Node *>(index.internalPointer());
    }

    static int rowOf(const Node *node, const Node *parent)
    {
        if (!node || !parent)
            return 0;
        for (std::size_t i = 0; i < parent->children.size(); ++i) {
            if (parent->children[i].get() == node)
                return static_cast<int>(i);
        }
        return 0;
    }

    std::unique_ptr<Node> m_root;
};
