#pragma once
// Reading a PinnedPropertiesWidget's tree in tests. Its value rows sit under
// group rows (By entity: entity → component → field), columns Property | Value.
#include <QAbstractItemDelegate>
#include <QString>
#include <QTreeWidget>
#include <QVector>

namespace pintest
{
    constexpr int kValueColumn = 1;

    inline void collectRows(QTreeWidgetItem* it, QVector<QTreeWidgetItem*>& out)
    {
        if (it->childCount() == 0)
        {
            if (it->parent())
                out.append(it); // a field row (groups always have rows under them)
            return;
        }
        for (int i = 0; i < it->childCount(); ++i)
            collectRows(it->child(i), out);
    }

    // Every field row, in display order.
    inline QVector<QTreeWidgetItem*> rows(QTreeWidget* tree)
    {
        QVector<QTreeWidgetItem*> out;
        for (int i = 0; tree && i < tree->topLevelItemCount(); ++i)
            collectRows(tree->topLevelItem(i), out);
        return out;
    }

    // "Component.field" as shown: the component group's label + the field's.
    inline QString property(const QTreeWidgetItem* it)
    {
        return it->parent() ? it->parent()->text(0) + QLatin1Char('.') + it->text(0) : it->text(0);
    }

    // The first field row whose "Component.field" ends with `suffix`.
    inline QTreeWidgetItem* row(QTreeWidget* tree, const QString& suffix)
    {
        for (QTreeWidgetItem* it : rows(tree))
            if (property(it).endsWith(suffix))
                return it;
        return nullptr;
    }

    inline QModelIndex index(QTreeWidget* tree, QTreeWidgetItem* it, int column = kValueColumn)
    {
        if (!it)
            return {};
        QTreeWidgetItem* p = it->parent();
        const QModelIndex parent = p ? index(tree, p, 0) : QModelIndex();
        const int r = p ? p->indexOfChild(it) : tree->indexOfTopLevelItem(it);
        return tree->model()->index(r, column, parent);
    }

    inline QAbstractItemDelegate* delegate(QTreeWidget* tree)
    {
        return tree->itemDelegate();
    }
} // namespace pintest
