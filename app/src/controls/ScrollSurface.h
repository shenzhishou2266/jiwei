// 滚动区内容列的"整块不透明页面底"。
//
// 解决的问题：QScrollArea(widgetResizable) 滚动时不是搬移缓存，而是把内容控件整体
// move()，于是 Qt 需要判断"能不能直接搬像素"。判断不通过时，滚动每一步都退化成重画
// 整个视口——内容越多越明显。允许搬像素的前提是内容控件"铺满自己整块矩形且不透明"，
// 也就是两件事同时成立：
//   1) WA_OpaquePaintEvent —— 告诉 Qt 这个控件在 paintEvent 里会画满每一个像素；
//   2) paintEvent 真的把整块矩形填上不透明底色。
// 只做其中一件都不生效（实测：只给不透明底色、不加标记：6.9ms/步；加上标记：4.2ms/步，
// 整帧重绘 6.9ms → 0.9ms）。
//
// 底色在 paintEvent 里现取当前主题色，而不是写进调色板 + setAutoFillBackground：
// 控件自持调色板后，换主题时 QApplication::setPalette 不会覆盖它，会停在旧配色上。
//
// 观感：底色就是页面底色，与"透明盖在窗口底色上"逐像素一致；如果窗口底色与该色不同，
// 才需要改用别的方式（或让本类接收颜色）。
#pragma once

#include <QPainter>
#include <QPaintEvent>
#include <QWidget>

#include "theme/Theme.h"

namespace jiwei
{

class ScrollSurface : public QWidget
{
public:
    explicit ScrollSurface(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_OpaquePaintEvent, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Theme::color(ThemeColor::Background));
    }
};

} // namespace jiwei
