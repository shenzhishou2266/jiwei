// 日历日期选择器（单日期模式）。
// 这里报表窗与时间线窗用的是同一个控件（只有宽不同：报表 180、时间线 120），
// 所以这里也是一份共用实现。
//
// 闭合态为按钮样式：有选中日期显示 "yyyy年MM月dd日"，未选中显示"选择日期"（TextTertiary），
// 按当前设计；**不画下拉箭头**（模板里有一个 6x6 箭头，但它不提供
// 额外信息，在 120 宽的时间线选择器里还会挤掉日期可读性，见 paintEvent 注释）。
// 点击弹出 324 宽的自绘月历卡片：月份导航 / 星期行 / 日格（今日描边、选中实色）/
// 底部"今天"按钮；日格行数按当月实际需要收缩（5 或 6 行），所以卡片高度会随之变化。
//
// 默认按钮尺寸 180x36（14,10 内边距 + 14px 文字 ≈ 40，这里收矮一档：
// 时间线一行里的筛选按钮/搜索框/重置都是 32，40 的选择器明显冒头）。
// 时间线 120 宽、报表 180 宽由调用方 setFixedSize 覆盖；月历弹窗始终按自身尺寸定位。
#pragma once

#include <QDate>
#include <QPointer>
#include <QPushButton>

namespace jiwei
{

/// 日期选择器按钮的默认高度（宽 180；时间线用 120x36）。
inline constexpr int kDatePickerHeight = 36;

class CalendarDatePicker : public QPushButton
{
    Q_OBJECT

public:
    explicit CalendarDatePicker(QWidget *parent = nullptr);

    /// 静默设置（不发出 dateChanged，供切换类型/前后导航时回填显示）。
    void setSelectedDate(QDate date);
    QDate selectedDate() const { return m_date; }

    /// 由月历弹窗回填选择结果：更新显示并发出 dateChanged。
    void applyPickedDate(QDate date);

    /// 清除选中：显示回"选择日期"，
    /// 若此前有选中则发出一次 dateChanged（无效 QDate 表示"不限"）。
    void clear();

    /// 调试（--calendar-shot）：展开月历并把弹窗离屏截图 + 关键几何写进文本，
    /// 用于核对"日期区与今天之间的留空"这类版式问题；month 有效时按该月渲染。
    void debugDumpCalendar(const QString &pngFile, const QString &textFile, QDate month = QDate());

signals:
    void dateChanged(QDate date);

protected:
    void paintEvent(QPaintEvent *event) override;
    /// 展开状态下的点击要"收起"而不是再展开
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void showCalendar();
    bool popupVisible() const;

    QDate m_date;
    // 月历弹窗（Qt::Popup，点外部自动关闭）。用 QPointer 是为了弹窗被关闭销毁后自动置空
    QPointer<QWidget> m_popup;
    // 弹窗被隐藏的时刻：Qt 处理"点击弹窗外部"时是先关弹窗、再把这次点击照常投递给按钮，
    // 于是紧接着的 clicked 会重新展开——用这个时刻把那次点击吃掉（见 mousePressEvent）。
    qint64 m_popupHiddenAt = 0;
};

} // namespace jiwei
