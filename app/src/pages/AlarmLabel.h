// 闹钟页 / 响铃卡共用的文本标签口径：像素字号 + Medium + 主题色 + 透明底 + 不吃鼠标。
// 两处以前各自复制过一段，字号 / 字重一改就会分家；这里只留一份。
#pragma once

#include <QColor>
#include <QFont>
#include <QLabel>
#include <QString>
#include <QWidget>

namespace jiwei
{

inline QLabel *makeAlarmLabel(const QString &text, int pixelSize, const QColor &color,
                              QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    font.setPixelSize(pixelSize);
    font.setWeight(QFont::Medium);
    label->setFont(font);
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(color.name()));
    label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return label;
}

} // namespace jiwei
