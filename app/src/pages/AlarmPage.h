// 闹钟页：页签、选中页、页总开关 / 页设置、闹钟行、空页与两扇对话框。
//
// 数据全部来自 `AppContext::alarms`（`AlarmRepository` 的值快照）；本页不读文件、
// 也不解析 JSON。每次编辑都走仓库的一条写事务；成功后仓库发 `changed()`，页面按
// 最新快照更新（页签只在页集合 / 选中页变化时重建，列表行按 id 复用、只换内容），
// 因此保存不会让列表闪一下，也不会把滚动位置和悬停态一起丢掉。
#pragma once

#include <QHash>
#include <QSet>
#include <QWidget>

#include <functional>

#include "alarms/AlarmRing.h"
#include "controls/RefreshGate.h"
#include "pages/AlarmEditFlow.h"
#include "pages/AlarmPageView.h"

class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QToolButton;
class QAbstractButton;
class QVBoxLayout;

namespace jiwei
{

struct AppContext;
class AlarmRepository;
class AlarmRingCard;
struct AlarmMutationResult;

class AlarmPageWidget : public QWidget
{
    Q_OBJECT

public:
    explicit AlarmPageWidget(const AppContext &context, QWidget *parent = nullptr);

    /// 核心记住的选中页 id（读失败时是内存里的第一页）；探针报它。
    QString selectedPageId() const;

    /// 外部改动 / 换数据目录后重读（只发一次 changed 的那条路之后由页面自己调）。
    void reload();

    /// 进度条读与响铃状态同一个时钟（MainWindow 注入控制器的时钟）。
    using Clock = std::function<QDateTime()>;
    void setClock(Clock clock);

    /// 当前响铃状态（MainWindow 的控制器发 `ringingChanged` 后调；Idle 隐藏卡片）。
    void setRinging(const AlarmRing &ring);

signals:
    /// 「关闭」按钮 / Esc：控制器停声并清状态（页面不持 10 秒表、不调 AudioService）。
    void ringingCloseRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void render();
    void updateBanner();
    void rebuildTabs();
    void rebuildContent();
    void rebuildTabButtons();
    void updatePageEnabledSwitch();
    QFrame *buildEmptyCard();
    QFrame *buildListCard();
    QWidget *buildAlarmRow();
    void updateListRows(const AlarmPage *page);
    void retireMissingRows(const QSet<QString> &alive);

    const AlarmPage *currentPage() const;
    void selectPageInCore(const QString &pageId);
    void openAddPage();
    void openPageSettings();
    void openAlarmEditor(const Alarm &alarm);
    void openAddAlarm();
    void deleteAlarm(const Alarm &alarm);
    void setPageEnabledFromUi(bool enabled);
    void setAlarmEnabledFromUi(const Alarm &alarm, bool enabled);
    void showMutationError(const QString &title, const AlarmMutationResult &result);
    /// 写流程的稳定 ports（write + 失败提示）；对话框那两个 draft 由各入口临时补上。
    AlarmEditPorts editPorts();
    /// 把一条 `AlarmWriteRequest` 映射到仓库的九个写入口。
    AlarmMutationResult writeAlarm(const AlarmWriteRequest &request);

    AlarmRepository *m_repository = nullptr;
    AlarmsSnapshot m_snapshot;
    /// 每次 render / setRinging 从 `m_snapshot + m_dismissedError + m_ring` 算出的显示值；
    /// 页面只把它绑到控件（ADR-0137）。
    AlarmPageView m_view;
    QString m_dismissedError;
    RefreshGate m_gate;

    QVBoxLayout *m_root = nullptr;
    QFrame *m_banner = nullptr;
    QLabel *m_bannerReason = nullptr;
    QLabel *m_pageTitle = nullptr;
    QLabel *m_pageSub = nullptr;
    QWidget *m_tabsRow = nullptr;
    QHBoxLayout *m_tabBarLayout = nullptr;
    QFrame *m_offHint = nullptr;
    QLabel *m_offHintLabel = nullptr;
    // 响铃卡只在闹钟模式页里画；控制器是状态机，卡片自己持显示状态与 100ms 表（ADR-0140）。
    AlarmRingCard *m_ringCard = nullptr;
    QScrollArea *m_contentScroll = nullptr;
    QWidget *m_content = nullptr;
    QVBoxLayout *m_contentLayout = nullptr;
    // 内容里的两张卡常驻、只切可见性；行按闹钟 id 复用（只在增删时建/退役）。
    // 整页重建会让列表在每次保存后闪一下、并把滚动位置顶回顶部。
    QFrame *m_emptyCard = nullptr;
    QLabel *m_emptyTitle = nullptr;
    QPushButton *m_emptyAdd = nullptr;
    QFrame *m_listCard = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    QPushButton *m_addRow = nullptr;
    QHash<QString, QWidget *> m_rowPool;
    // render 是否正跑在 showEvent 里：此时页面还没真正可见，不能冻重绘 / 抽布局请求。
    bool m_inShowEvent = false;
    // 当前内容区画的是哪一页：换页时把滚动位置归零，同页增删则保持。
    QString m_shownPageId;
    // 页签只有在页集合 / 页名 / 启用态 / 选中页真的变了时才重建。
    AlarmPageView::Tabs m_shownTabs;
    QAbstractButton *m_pageEnabledSwitch = nullptr;
    QToolButton *m_more = nullptr;
};

} // namespace jiwei
