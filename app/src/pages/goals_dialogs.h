// 添加目标 / 目标详情对话框（添加目标窗 / 目标详情窗）。
//
// 两扇窗共用的版式（输入卡、类型标签、胶囊按钮、多行输入框）在
// `pages/GoalFormWidgets.h`；本头文件只留**接口**，实现都在 `pages/GoalDialogs.cpp`。
// 这样只打开详情窗的探针/测试不必把添加窗的布局代码也编进来。
#pragma once

#include <QByteArray>
#include <QDialog>
#include <QString>
#include <QtGlobal>

#include <functional>

#include "pages/GoalDetailForm.h"

class QLabel;
class QLineEdit;
class QResizeEvent;
class QScrollArea;
class QShowEvent;
class QTextEdit;
class QWidget;

namespace jiwei
{

struct AppContext;
struct GoalDetails;
class DialogButton;
class GoalTypeSelector;
class HoverCardFrame;

/// 详情窗一次保存的请求：`changedMask` 只置位用户改过的字段（位见
/// `data/GoalFields.h`），未置位的值不参与写入（核心保留磁盘上的最新值）。
struct GoalDetailSaveRequest
{
    QString goalId;
    quint32 changedMask = 0;
    GoalDetailValues values;
};

/// 保存端口：返回 true 才算写成，对话框才关闭。false（句柄没拿到 / 核心拒绝 /
/// 目标已不存在）时调用方已经提示过错误，对话框保留草稿并留在屏幕上。
using GoalDetailSaveHandler = std::function<bool(const GoalDetailSaveRequest &)>;

/// 添加 / 添加子目标对话框（添加目标窗版式 + 添加目标窗版式.cs）。
///
/// 版式逐项按现行设计：窗口 480x440（居中于父窗口）、网格边距 24、
/// 内部滚动区（细滚动条）+ 布局外边距=0,0,16,0，自上而下为
///  1) 标题行（Margin 0,0,0,8）：5px 主题色圆点 + 8 间距 + "目标标题" 15px SemiBold
///     + 24 间距 + 类型标签组（长远/短期/重复，标签之间 8）
///  2) 标题输入卡（输入框 MinHeight=48、Padding 12,14、15px）
///  3) 描述小标题行（Margin 0,20,0,10）
///  4) 描述输入卡（输入框 MinHeight=100、Padding 12、可换行、Enter 换行）
///  5) 按钮行（Margin 0,30,0,0、右对齐）：取消 90x40 HoverColor + 间距 14 + 添加 90x40
///     AccentColor，两者圆角 10、悬停放大 1.05
class AddGoalDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AddGoalDialog(const QString &windowTitle, QWidget *parent = nullptr);

    QString goalTitle() const;
    QString description() const;
    int goalType() const;

    /// 调试辅助（--debug-addgoal-grow）：描述输入框。灌文本用逐字符投递按键，
    /// 与真实输入同一时机（见 main.cpp 里那段说明）。
    QTextEdit *descriptionEdit() const;

    /// 把关键控件的几何（相对本对话框、逻辑像素）写进文本文件（--debug-dump-addgoal 用）：
    /// 版式还原靠数值核对，不靠目测截图。
    void dumpGeometry(const QString &path) const;

    /// 外层滚动区的竖直滚动范围（>0 说明内容列高于视口，由细滚动条滚动）。
    int verticalScrollRange() const;

    /// 调试辅助：外层滚动区当前滚动位置（核对"打字时光标是否被带进视野"）。
    int verticalScrollValue() const;

    /// 调试辅助：内容列（滚动区的 widget）高度。
    int scrollContentHeight() const;

    /// 调试辅助：外层滚动区本身。
    QScrollArea *scrollArea() const;

    /// 调试辅助：描述输入卡高度（核对"输入卡随内容长高"）。
    int descriptionCardHeight() const;

protected:
    /// 同 GoalDetailDialog：暗色主题下新窗口上屏第一帧会被系统按 COLOR_WINDOW（白）擦一遍，
    /// 这里改成用主题底色擦，避免"先白闪一下再变暗"。
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    /// 空标题弹提示（不关闭），否则带出字段并关闭。
    void confirmAdd();

    /// 内容列宽：视口宽度扣掉常驻的滚动槽。
    int contentColumnWidth() const;
    /// 内容列宽对齐可用宽度（见构造函数里 setMaximumWidth 处的说明）。
    void syncContentWidth();

    QScrollArea *m_scroll = nullptr;
    QWidget *m_titleRow = nullptr;
    QWidget *m_descriptionHeader = nullptr;
    GoalTypeSelector *m_typeSelector = nullptr;
    HoverCardFrame *m_titleCard = nullptr;
    HoverCardFrame *m_descriptionCard = nullptr;
    QLineEdit *m_titleEdit = nullptr;
    QTextEdit *m_descriptionEdit = nullptr;
    DialogButton *m_cancel = nullptr;
    DialogButton *m_add = nullptr;
};

/// 目标详情对话框。
///
/// 版式逐项对齐版式：窗口 600x820、网格边距 24、内容列右边距 16（滚动区
/// 里布局的外边距=0,0,16,0，即给细滚动条留出滚动槽），自上而下为
///  1) 元信息行："创建时间 yyyy-MM-dd HH:mm" + "累计时长 …（本目标 … + 子目标 …）"
///  2) 标题行：5px 主题色圆点 + "目标标题" + 类型标签（长远/短期/重复，间距 24 起）
///  3) 标题输入卡（48 高、内容垂直居中）
///  4) 「目标描述」小标题 + 100 高输入卡
///  5) 「过程分析（关键点）」小标题 + 100 高输入卡
///  6) 「结果反馈」小标题 + 100 高输入卡
///  7) 右对齐按钮行：取消（HoverColor）+ 保存（AccentColor），90x40、间距 14
class GoalDetailDialog : public QDialog
{
    Q_OBJECT

public:
    /// 构造只收一份 `GoalDetails`（四个文本字段 + 类型 / 创建时间 / 两种时长）：
    /// 此前是十个位置参数，调用点顺序一错就是“把描述显示成过程分析”。
    GoalDetailDialog(const AppContext &context, const GoalDetails &details,
                     QWidget *parent = nullptr);

    QString goalTitle() const;
    QString description() const;
    QString processAnalysis() const;
    QString resultFeedback() const;
    int goalType() const;

    /// 调试辅助（--debug-modeless）：往描述框追加文本，验证输入卡是否随内容长高。
    void appendDescription(const QString &text);
    /// 调试辅助：把焦点给描述框（模拟用户点进去开始打字）。
    void focusDescription();

    /// 调试辅助（--debug-modeless）：外层滚动区的竖直滚动范围。>0 说明内容列确实被
    /// 多行输入框撑高了、由外层细滚动条滚动（外层滚动区的行为）。
    int verticalScrollRange() const;

    /// 调试辅助（--debug-detail-perf）：外层滚动区（滚动/重绘耗时量测用）。
    QScrollArea *scrollArea() const;

    /// 调试辅助（--debug-detail-perf）：把"按需刷新累计时长"走的那段逻辑单独跑
    /// iterations 次，返回平均耗时（微秒）。**含义已随实现改变**：它不再代表"每秒的常驻
    /// 开销"，而是"goals.json 真的变了时刷新一次"的成本（一次窄查询 = 一次整份解析）。
    qint64 debugDurationRefreshMicros(int iterations);

    /// 探针：详情窗打开至今真正问过几次 goals.json（一次窄查询 = 一次整份解析）。
    /// 空闲验收看它不长；外部写一次 goals.json 后应恰好 +1。
    qint64 durationLoads() const;

    /// 探针：当前累计时长标签的文案（核对"外部写一次后标签更新一次"）。
    QString durationLabelText() const;

    QTextEdit *descriptionEdit() const;
    int descriptionCardHeight() const;

    /// 调试辅助（--debug-detail-save）：走"保存"按钮的同一段逻辑（含类型标签切换）。
    void debugSave(const QString &titleSuffix, int type);

    /// 保存端口（GoalsPage 装配）：返回 true 才 `accept()`。没有端口时（探针/测试
    /// 直接建对话框）按旧行为关闭——生产端只有 GoalsPage 一处，必定装。
    void setSaveHandler(GoalDetailSaveHandler handler);

    /// 把关键控件的几何（相对本对话框、逻辑像素）写进文本文件（--debug-dump-detail 用）：
    /// 版式还原靠数值核对，不靠目测截图。
    void dumpGeometry(const QString &path) const;

signals:
    /// 详情里点「打开分析板」：目标 id 带出去，由 GoalsPage 走一目标一窗的注册表。
    void boardRequested(const QString &goalId);

protected:
    /// 暗色主题下"目标页右键 → 菜单点详情"会整窗白闪一帧：这里把系统那次擦除接管成
    /// "用主题底色填"，上屏第一帧就是主题色（见 GoalDialogs.cpp 的实现说明）。
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    /// 保存：算出脏字段 → 走保存端口；成功才关闭（
    /// 保存成功后关闭）。失败时草稿与窗口都留着（ADR-0164）。
    void saveAndClose();

    /// 当前控件里的五个值（文本按旧口径 trim，空标题允许）。
    GoalDetailValues currentValues() const;

    /// 内容列宽：视口宽度扣掉常驻的滚动槽（ThinScrollBar 的固定厚度见 HoverEffects）。
    int contentColumnWidth() const;
    /// 内容列宽对齐可用宽度（说明见构造函数里 content->setMaximumWidth 处）。
    void syncContentWidth();

    /// 创建时间文本（创建时间（yyyy-MM-dd HH:mm））。
    QString createdAtText() const;
    /// 时长格式化：
    /// 分解口径在核心层（jiwei-core::format，经 FFI 取文案），这里不再自行分解。
    static QString formatDuration(int totalSeconds);
    /// 累计时长 = 本目标 + 子目标，仅在 >0 时显示。
    void updateDurationDisplay();
    /// goals.json 真的变了之后重读该目标的时长（即时刷新）：
    /// 窄查询一次完成加载/查找/释放；目标已不存在（被删）时保持原显示。
    /// **不再由 1s 定时器驱动**——触发点只有 Watcher 的 `dataChangedPaths`（见构造函数）。
    void refreshDuration();

    const AppContext &m_context;
    QString m_goalId;
    qint64 m_createdAtEpoch = 0;
    int m_elapsedSeconds = 0;
    int m_elapsedWithChildren = 0;
    qint64 m_durationLoads = 0;
    /// 打开时那一份字段值：保存时只把与它不同的字段置位（ADR-0164）。
    GoalDetailForm m_form;
    GoalDetailSaveHandler m_saveHandler;

    QScrollArea *m_scroll = nullptr;
    QWidget *m_metaRow = nullptr;
    QWidget *m_titleRow = nullptr;
    QWidget *m_descriptionHeader = nullptr;
    QWidget *m_processHeader = nullptr;
    QWidget *m_resultHeader = nullptr;
    QLabel *m_timeLabel = nullptr;
    QLabel *m_durationLabel = nullptr;
    GoalTypeSelector *m_typeSelector = nullptr;
    HoverCardFrame *m_titleCard = nullptr;
    HoverCardFrame *m_descriptionCard = nullptr;
    HoverCardFrame *m_processCard = nullptr;
    HoverCardFrame *m_resultCard = nullptr;
    QLineEdit *m_titleEdit = nullptr;
    QTextEdit *m_descriptionEdit = nullptr;
    QTextEdit *m_processEdit = nullptr;
    QTextEdit *m_resultEdit = nullptr;
    DialogButton *m_cancel = nullptr;
    DialogButton *m_save = nullptr;
};

} // namespace jiwei
