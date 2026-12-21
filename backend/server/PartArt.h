// Generates a clean SVG illustration for parts that have no uploaded photo yet.
#pragma once
#include <QByteArray>
#include <QString>

QByteArray partPlaceholderSvg(const QString &category, const QString &partNo);
