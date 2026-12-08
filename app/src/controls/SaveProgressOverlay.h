// 保存期间的**进度圈**（替代等待光标）。
//
// 为什么不用 `Qt::WaitCursor`：等待光标只有一个形状，用户看不出"在干活"还是"已经卡死"；
// 而且时间一长，整窗都只有一个箭头旁的小沙漏，很像无响应。这里改成窗口中央的一张小卡片：
//   - 左边一个圆环，**按已处理的图片数推进**（`3/8`），不是永远转圈；
//   - 没有图片可解（只挂语音 / 引用型）时才是短促的不确定圆环——那种保存通常几十毫秒就结束，
//     连这张卡片都来不及显示（延迟 180ms 才上屏，避免每次保存闪一下）；
//   - 超过 6 秒仍是同一张图（大图解码 / PNG 编码）时，第二行改成"图片较大，仍在处理"，
//     让"进度没动"有解释，而不是看起来像死了。
//
// 它是窗口的**普通子控件**（不是顶层窗）：窗口移动 / 关闭时自动跟着走；`Qt::WA_Transparent
// ForMouseEvents` 保证它不会吃掉点击（保存期间本来也把输入卡置灰了）。
#pragma once

#include <QElapsedTimer>
#include <QWidget>

#include <functional>
#include <utility>

class QTimer;

namespace jiwei
{

class SaveProgressOverlay : public QWidget
{
public:
    /// 返回（已完成图片数，总图片数）。由窗口从 `AttachmentSaveJob` 的原子进度读出来；
    /// 本控件只负责画，不持有任务。
    using ProgressProvider = std::function<std::pair<int, int>()>;

    explicit SaveProgressOverlay(QWidget *parent = nullptr);

    /// 开始一次保存的可视反馈：180ms 后才真正显示（太快完成的保存不闪）。
    /// 重复调用会重置上一次的计时。
    void start(ProgressProvider provider);
    /// 保存结束 / 取消 / 失败：停表、隐藏、清掉 provider。
    void stop();

    bool isActive() const { return m_provider != nullptr; }

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void reposition();
    void refreshFromProvider();

    ProgressProvider m_provider;
    QTimer *m_delayTimer = nullptr;
    QTimer *m_tickTimer = nullptr;
    QElapsedTimer m_elapsed;
    int m_done = 0;
    int m_total = 0;
};

} // namespace jiwei
