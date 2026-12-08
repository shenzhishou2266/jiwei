// 卡片上那一行「展开更多 / 收起」：一行可点的强调色小字（悬停变色、整行都是落点）。
//
// 为什么不复用正文那一行开关（`CardText` 画在正文第 N 行下面那一行）：
//   - 那一行是正文控件**自己的一部分**（落在哪儿由正文有几行决定），而附件区这一行是一块
//     **独立**的控件（挂在附件区末尾，与缩略图/文件行有几行无关）；
//   - 但两者必须**长得一样**——画法与行高因此取自同一处（`card_text::paintLinkRow` /
//     `card_text::toggleHeight`），不是各写一份。分家了不会报错，只会"两行看着不像一家人"。
//
// 落点：整行（不是只有文字那几个字），与正文那一行同一条手感。
#pragma once

#include "controls/CardText.h" // card_text::paintLinkRow / toggleHeight（观感只有一份）
#include "theme/Theme.h"

#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QWidget>

#include <functional>

namespace jiwei
{

class LinkRow : public QWidget
{
    // 带 Q_OBJECT：探针要能按类型找到它（`findChildren<LinkRow*>()`，卡片的附件区那一行
    // 就靠它数"收起/展开"），与 `ImageStrip` / `AttachmentPreviewArea` 同一条理由。
    Q_OBJECT

public:
    explicit LinkRow(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("jiweiLinkRow"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true); // 悬停要变色
        Theme::setTransparentBackground(this);
        setFixedHeight(card_text::toggleHeight(linkFont()));
    }

    void setText(const QString &text)
    {
        m_text = text;
        update();
    }
    QString text() const { return m_text; }

    /// 点这一行要做什么（与 `ImageStrip::setOnClick` 同一种给法：这个控件不碰窗口的状态）。
    void setClickHandler(std::function<void()> handler) { m_onClick = std::move(handler); }

    /// 探针：走一次"点这一行"（调的是同一个 handler，与用户点击同一条路）。
    void debugClick() { if (m_onClick) m_onClick(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setFont(linkFont());
        card_text::paintLinkRow(painter, rect(), m_text, m_hovered);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_onClick) {
            m_onClick();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        setHovered(true);
        QWidget::mouseMoveEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        setHovered(false);
        QWidget::leaveEvent(event);
    }

private:
    /// 与正文那一行同一个口径（控件自己的字体派生成 12px）。
    QFont linkFont() const
    {
        QFont linkFont = font();
        linkFont.setPixelSize(12);
        return linkFont;
    }

    void setHovered(bool hovered)
    {
        if (m_hovered != hovered) {
            m_hovered = hovered;
            update();
        }
    }

    QString m_text;
    bool m_hovered = false;
    std::function<void()> m_onClick;
};

} // namespace jiwei
