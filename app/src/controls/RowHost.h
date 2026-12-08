// 时间线的行池（`app/src/controls/RowHost.{h,cpp}`）。
//
// 它只做三件事：**主键 → 控件**的跨轮复用、**一轮的取用账**（`beginRound` / `claim` /
// `hideUnclaimed`）、以及固定的**退役顺序**（hide → 脱离父级 → `deleteLater`）。
// 挂哪儿、怎么排、什么时候退役仍由调用方决定——时间线自己算可见行、自己挂载、自己重排。
//
// **它不是通用列表框架**（ADR-0073）。ADR-0011 曾把四个宿主的"重建形状"收进来，但真正
// 键控复用的只有时间线（键 = 时间戳+分类+内容+**附件**）；目标页是**嵌套挂载**（子卡片挂进
// 父卡片的布局），报表窗按**序号**复用，两者要的挂载/剪枝规则都不同。于是
// `reconcile` / `Options` / 自动补挂 / 滚动恢复那一半只有测试在调，接口比实现还宽——
// 架构审查候选 3 按删除测试删掉，只留时间线真正用的方法（外加目标页用的两个静态滚动 helper）。
//
// 三条约束（改动前先读）：
//   1. 主键是**这一行的身份**，不是位置下标；同键在两轮之间拿到同一个控件。
//      空主键 = 一次性行：不进池、不参与复用、也不归 `clear()` 管（时间线只用非空键）。
//   2. 退役默认**推迟销毁**：先 `hide()`，再脱离父级，最后 `deleteLater()`。只
//      `removeWidget` 不够（控件还是子控件）；`setParent(nullptr)` 会让它变成顶层窗口，
//      `deleteLater` 之前会闪一下（时间线实测闪出 3 个 200x93 的顶层小窗）。
//   3. `claim()` **不负责挂载**：挂哪儿由调用方决定。时间线在挂载前会先摘掉布局项、再按
//      结果顺序挂回——Qt 不保证对已在布局里的控件按调用顺序重排（ADR-0013）。
#pragma once

#include <QHash>
#include <QLayout>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace jiwei
{

class RowHost
{
public:
    RowHost() = default;
    /// 只需要布局：挂载/排序由调用方做，宿主只负责从布局里摘掉退役的行。
    explicit RowHost(QLayout *layout);
    void setLayout(QLayout *layout);

    /// 池里当前的控件数（= 曾经建过、还活着的键控行）。探针用。
    int pooledCount() const { return m_pool.size(); }

    /// 池里所有主键（顺序不定；探针与调试用）。
    QStringList pooledKeys() const { return m_pool.keys(); }

    /// **开始一轮**：清掉上一轮的取用记录。
    ///
    /// 用法固定为：`beginRound()` → 逐行 `claim()`（并把行挂上/显示）→ `hideUnclaimed()`。
    /// 不调它的后果：`m_claimed` 只增不减，`hideUnclaimed()` 会认为所有行这一轮都还在用，
    /// 一个都不隐藏——切筛选时不属于该档的行照样留在屏幕上（"切 tab 分类显示不对"）。
    void beginRound()
    {
        m_claimed.clear();
    }

    /// 取用一行：同主键的行复用同一个控件；不存在就让 `create()` 建一个。
    ///
    /// 注意 `claim()` **不负责挂载**（见文件头约束 3），也**不负责显示**：
    /// 调用方把自己要显示的行 `show()` 出来，收尾用 `hideUnclaimed()` 隐藏没取用的。
    template <typename Create>
    QWidget *claim(const QString &key, Create &&create)
    {
        if (key.isEmpty()) {
            return create(); // 一次性行：不记账（调用方自己负责它的生命周期）
        }
        if (QWidget *existing = m_pool.value(key, nullptr)) {
            m_claimed.insert(key);
            return existing;
        }
        QWidget *created = create();
        if (created == nullptr) {
            return nullptr;
        }
        m_pool.insert(key, created);
        m_claimed.insert(key);
        return created;
    }

    /// 保留的键对应的行控件（不在池里时返回 nullptr）。给"模式变了要换掉这一行"的调用方：
    /// 主键只含数据身份，不含呈现形态（普通/编辑卡片共用一个键），形态切换时得显式换掉。
    QWidget *pooledRow(const QString &key) const { return m_pool.value(key, nullptr); }

    /// 把这一轮**没被取用**的行隐藏起来（只隐藏，不销毁——切筛选时切回来还是同一个控件）。
    void hideUnclaimed();

    /// 立刻退役某一行（不受主键约束）：调用方发现"这一行没法就地更新"时，用它把旧行
    /// 换掉再建一条新的。会把它从池里摘掉，所以下一次 `claim()` 必定新建。
    void retireNow(QWidget *row);

    /// 整池退役（探针里"把卡全部换一遍"用）。已取用的账一并清掉。
    void clear();

    /// 滚动位置：调重建前后不丢。
    ///
    /// 接受任意控件并**沿父链向上找最近的外层 `QScrollArea`**——目标页 `showEvent` 里
    /// "重建前存 / 重建后恢复"那三行用它即可，不必自己去找滚动区。
    static int scrollValueOf(QWidget *anywhere);
    static void setScrollValueOf(QWidget *anywhere, int value);

private:
    /// 退役一行：从布局里摘掉 → hide → 脱离父级 → `deleteLater`（见文件头约束 2）。
    void retire(QWidget *row);

    QLayout *m_layout = nullptr;
    /// 主键 → 行控件（只有带主键的行才参与跨轮复用）。
    QHash<QString, QWidget *> m_pool;
    /// 本轮 `claim()` 取用过的键。
    QSet<QString> m_claimed;
};

} // namespace jiwei
