#pragma once
// Qt value types as component members.
#include "Advanced.h"

#include <reflect/Reflect.h>

#include <QColor>
#include <QList>
#include <QObject> // defines emit, which flecs.h must survive
#include <QString>
#include <QVector>

namespace game
{
    struct REFLECT(component, all) QtThings
    {
        QString title = QString::fromUtf8("untitled");
        QColor tint = QColor(16, 32, 48, 64);
        QVector<double> samples;
        QVector<QString> names;
        QList<int> ids;
        QVector<Vec2f> path; // a vector of the plugin's own type
    };
}
