// **媒体缓存共用的一本账**（ADR-0087）：一个字节上界 + 一份总账，三份备忘都向它借。
//
// 为什么要有它：图片缩略图、视频缩略图、容器头事实原本各自封顶（图片 48 MB、视频另 48 MB），
// 合计上界 96 MB——比主窗的 private 基线（约 52 MB）还大。而且没有任何一处回答得出"媒体缓存
// 一共占了多少"：探针只能把三份各自报的数加起来，路径表（`m_sources` / `m_facts`）还是无界的。
//
// 现在只有一个 `MediaBudget`：每条进表的东西按**字节**记在它上面（位图记 `sizeInBytes()`，
// 路径表记路径 + 节点的一条保守估计），超过上限就淘汰**全局最久没用**的那一条——不管它住在
// 图片、视频还是容器头那一份里。于是"一共占多少"这个问题只有这一个答案（`usedBytes()`）。
//
// **为什么是 48 MB**：那是改动前**一份**图片备忘的上限，实测已经够铺满任何一屏（一张
// 180×120 的 RGB32 约 77 KB，折算六百多张；360 那一档的视频缩略图一张约 0.3 MB，折算一百
// 多段）。让三份合用这同一个 48 MB，最坏情况从 96 MB 降到 48 MB（-50%），且没有比旧的单份
// 上限更小；真实数据（57 张图 / 2 个视频）离它还远，行为不变。
//
// **线程**：与它服务的三份备忘一样，只在 GUI 线程用，不做锁。将来若有后台线程读，先在这里
// 加锁/线程断言。
#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include <algorithm>
#include <iterator>
#include <limits>
#include <list>
#include <utility>

namespace jiwei
{

class MediaBudget;

/// 借账本的一张表（由 `MediaBudget` 在超限时淘汰它最久没用的那一条）。
///
/// 只暴露账本需要的三件事：有几条、最久没用的那一条是什么时候用的、淘汰它。具体的
/// key/value 与 LRU 顺序留在 `BudgetedLruCache` 里。
class MediaBudgetClient
{
public:
    virtual ~MediaBudgetClient() = default;

    virtual qsizetype entryCount() const = 0;
    /// 最久没用那一条的全局序号；空表返回 `quint64` 最大值（账本据此跳过它）。
    virtual quint64 oldestUse() const = 0;
    /// 淘汰最久没用的一条。空表返回 false。
    virtual bool evictOldest() = 0;
};

/// 一份字节账本：`usedBytes() <= maxBytes()` 是它的硬约束（每一条进表的东西都先记账，
/// 记完立刻 `trim()`）。多个表可以挂在同一本账上。
class MediaBudget
{
public:
    /// 一份旧图片备忘的额度：见文件头的理由。
    static constexpr qsizetype kDefaultMaxBytes = 48 * 1024 * 1024;

    explicit MediaBudget(qsizetype maxBytes = kDefaultMaxBytes)
        : m_maxBytes(std::max<qsizetype>(0, maxBytes))
    {
    }

    qsizetype maxBytes() const { return m_maxBytes; }
    qsizetype usedBytes() const { return m_usedBytes; }

    /// 改上界（单测用它把账本压到几 KB，不必真塞 48 MB）；改完立刻按新上界淘汰。
    void setMaxBytes(qsizetype maxBytes)
    {
        m_maxBytes = std::max<qsizetype>(0, maxBytes);
        trim();
    }

    void attach(MediaBudgetClient *client)
    {
        if (client != nullptr && !m_clients.contains(client)) {
            m_clients.append(client);
        }
    }

    void detach(MediaBudgetClient *client) { m_clients.removeAll(client); }

    /// 记一笔（正数进表、负数出表）。调用方随后要 `trim()`（`BudgetedLruCache` 已经做了）。
    void charge(qsizetype bytes) { m_usedBytes += bytes; }

    /// 超限就反复淘汰**全局**最久没用的那一条，直到不超或没有可淘汰的。
    void trim()
    {
        while (m_usedBytes > m_maxBytes) {
            MediaBudgetClient *victim = nullptr;
            quint64 oldest = std::numeric_limits<quint64>::max();
            for (MediaBudgetClient *client : std::as_const(m_clients)) {
                if (client->entryCount() == 0) {
                    continue;
                }
                const quint64 use = client->oldestUse();
                if (use < oldest) {
                    oldest = use;
                    victim = client;
                }
            }
            if (victim == nullptr || !victim->evictOldest()) {
                break;
            }
        }
    }

private:
    qsizetype m_maxBytes = kDefaultMaxBytes;
    qsizetype m_usedBytes = 0;
    QVector<MediaBudgetClient *> m_clients;
};

/// **按字节计费、按全局 LRU 淘汰**的小表（图片位图 / 视频缩略图 / 图片源尺寸 / 容器头事实
/// 都用它）。
///
/// 与 `QCache` 的差别只有一条：额度不是自己的。每一条都向 `MediaBudget` 借钱，所以图片与
/// 视频会互相挤出对方——这正是"一个总预算"要的效果。`maxEntries > 0` 时另加一条条数硬上限
/// （路径表用它，免得 48 MB 的字节额度在路径很短时折算成几十万条）。
template <typename Value>
class BudgetedLruCache : public MediaBudgetClient
{
public:
    explicit BudgetedLruCache(MediaBudget *budget = nullptr, qsizetype maxEntries = 0,
                              qsizetype ownMaxBytes = MediaBudget::kDefaultMaxBytes)
        : m_ownBudget(ownMaxBytes)
        , m_budget(budget != nullptr ? budget : &m_ownBudget)
        , m_maxEntries(std::max<qsizetype>(0, maxEntries))
    {
        m_budget->attach(this);
    }

    ~BudgetedLruCache() override
    {
        clear();
        m_budget->detach(this);
    }

    BudgetedLruCache(const BudgetedLruCache &) = delete;
    BudgetedLruCache &operator=(const BudgetedLruCache &) = delete;
    BudgetedLruCache(BudgetedLruCache &&) = delete;
    BudgetedLruCache &operator=(BudgetedLruCache &&) = delete;

    /// 命中就把它挪到"刚用过"那一端（这决定了超限时谁先走）；没命中返回 nullptr。
    const Value *object(const QString &key)
    {
        auto it = m_entries.find(key);
        if (it == m_entries.end()) {
            return nullptr;
        }
        touch(key);
        it->stamp = ++m_clock;
        return &it.value().value;
    }

    /// 记一条（同 key 先移除旧的）。`cost` 是这条占的字节数；失败那一档至少记 1（见视频备忘）。
    void insert(const QString &key, Value value, qsizetype cost)
    {
        remove(key);
        const qsizetype bytes = std::max<qsizetype>(0, cost);
        Entry entry;
        entry.value = std::move(value);
        entry.cost = bytes;
        entry.stamp = ++m_clock;
        m_entries.insert(key, std::move(entry));
        m_order.push_back(key);
        m_pos.insert(key, std::prev(m_order.end()));
        m_totalCost += bytes;
        m_budget->charge(bytes);

        while (m_maxEntries > 0 && m_entries.size() > m_maxEntries) {
            evictOldest();
        }
        m_budget->trim();
    }

    void clear()
    {
        while (evictOldest()) {
        }
    }

    qsizetype size() const { return m_entries.size(); }
    qsizetype totalCost() const { return m_totalCost; }

    qsizetype entryCount() const override { return m_entries.size(); }

    quint64 oldestUse() const override
    {
        if (m_order.empty()) {
            return std::numeric_limits<quint64>::max();
        }
        return m_entries.value(m_order.front()).stamp;
    }

    bool evictOldest() override
    {
        if (m_order.empty()) {
            return false;
        }
        remove(m_order.front());
        return true;
    }

private:
    struct Entry
    {
        Value value;
        qsizetype cost = 0;
        quint64 stamp = 0;
    };

    /// 把 key 挪到"刚用过"那一端。`std::list::splice` 不失效迭代器，所以 `m_pos` 不用改。
    void touch(const QString &key)
    {
        auto pos = m_pos.find(key);
        if (pos == m_pos.end()) {
            return;
        }
        m_order.splice(m_order.end(), m_order, *pos);
    }

    void remove(const QString &key)
    {
        auto it = m_entries.find(key);
        if (it == m_entries.end()) {
            return;
        }
        const qsizetype bytes = it->cost;
        m_entries.erase(it);
        m_totalCost -= bytes;
        m_budget->charge(-bytes);

        auto pos = m_pos.find(key);
        if (pos != m_pos.end()) {
            m_order.erase(*pos);
            m_pos.erase(pos);
        }
    }

    /// 没有外部账本时自己也有一本（单测/独立使用者不必先造一个 `MediaBudget`）。
    /// 声明在 `m_budget` 之前：它要先构造，指针才有意义。
    MediaBudget m_ownBudget;
    MediaBudget *m_budget = nullptr;
    qsizetype m_maxEntries = 0;
    QHash<QString, Entry> m_entries;
    /// 用过的顺序：front = 最久没用，back = 刚用过。
    std::list<QString> m_order;
    QHash<QString, std::list<QString>::iterator> m_pos;
    qsizetype m_totalCost = 0;
    quint64 m_clock = 0;
};

} // namespace jiwei
