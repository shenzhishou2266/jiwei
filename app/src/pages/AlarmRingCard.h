// 响铃卡（ADR-0140）：页签下方那张只活 10 秒的卡。它自己持有显示的 ring 值、逐条 label、
// 提示音关闭行、3px 进度条与 16ms 表（约 60fps）；页面只把控制器状态转进来，并在关卡片时转发信号。
//
// 进度用 `ringProgressPermille(ring, now)` 的原口径；时钟由 MainWindow 注入，探针的假时钟
// 因此仍与 10 秒状态同源。
#pragma once

#include <QDateTime>
#include <QFrame>

#include <functional>

#include "alarms/AlarmRing.h"
#include "pages/AlarmPageView.h"

class QLabel;
class QProgressBar;
class QTimer;
class QVBoxLayout;

namespace jiwei
{

class AlarmRingCard : public QFrame
{
    Q_OBJECT

public:
    using Clock = std::function<QDateTime()>;

    explicit AlarmRingCard(QWidget *parent = nullptr);

    void setClock(Clock clock);
    /// 控制器发来的一轮状态 + 已经算好的静态文案；Idle 时收起并停表。
    void setRing(const AlarmRing &ring, const AlarmRingView &view);
    /// 显示 / 切回闹钟页时按当前 deadline 重算剩余；状态本身不变。
    void refresh();
    bool isRinging() const { return m_ring.isRinging(); }

signals:
    /// 「关闭」按钮：页面把它转给控制器的 closeRing()。
    void closeRequested();

private:
    void applyState();
    void applyView();
    void updateProgress();

    AlarmRing m_ring;
    AlarmRingView m_view;
    Clock m_clock;
    QLabel *m_title = nullptr;
    QVBoxLayout *m_itemsLayout = nullptr;
    QLabel *m_soundOff = nullptr;
    QProgressBar *m_progress = nullptr;
    QTimer *m_progressTimer = nullptr;
};

} // namespace jiwei
