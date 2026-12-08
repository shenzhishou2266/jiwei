// 启动预热的"一步一让"队列（架构审查候选 2 / ADR-0072）。
//
// 原来的形状：主窗首次上屏后 200 ms，一个同步回调里把统计与目标的预热连着做完
// （大夹具上两份各 ≈48 ms），事件循环一次都不转。用户如果正好在这段时间操作，会撞上
// 一段最长接近 100 ms 的忙。
//
// 这一层只回答"这几步怎么排"：**一步一拍**——每个 step 跑完重新起一次 0ms 单次表，
// 中间回到事件循环，输入、重绘与计时器都能插进来。step 返回 false = 整条队列停掉
// （例如主窗已经隐藏）；"这一页不用预热了"不返回 false，跳过它继续下一项。
//
// 为什么不是线程：这些 step 都要碰控件（建卡片、落文本），只能在 GUI 线程跑。
// 这里要的不是并行，而是**让出**。也不做全局单例：持有者就是主窗。
#pragma once

#include <QTimer>
#include <QVector>

#include <functional>
#include <utility>

namespace jiwei
{

class IdleWarmup
{
public:
    /// 返回 false = 停止整条队列；返回 true = 继续下一步。
    using Step = std::function<bool()>;

    /// `delayMs` 是**步与步之间**的间隔（0 = 下一个事件循环拍；测试可以放大它）。
    /// 第一步也要等这一拍：调用 `start()` 不会同步跑任何 step。
    explicit IdleWarmup(int delayMs = 0)
    {
        m_timer.setSingleShot(true);
        m_timer.setInterval(delayMs);
        // 以定时器自己为 context：本对象析构时连接随定时器一起消失。
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { runNext(); });
    }

    /// 排队一步。只能在 `start()` 之前调（队列跑起来之后不再接受新 step）。
    void enqueue(Step step) { m_steps.append(std::move(step)); }

    /// 起跑：第一个 step 在下一个事件循环拍执行。
    void start()
    {
        if (m_running || m_steps.isEmpty()) {
            return;
        }
        m_running = true;
        m_next = 0;
        m_timer.start();
    }

    /// 停掉并清空：已经跑过的不回滚，没跑的不会再跑。
    void cancel()
    {
        m_timer.stop();
        m_running = false;
        m_steps.clear();
        m_next = 0;
    }

    bool isRunning() const { return m_running; }

    /// 已经取出来跑过的 step 数（只给测试与探针看；生产调用方不需要）。
    /// `cancel()` 会把它清零——它跟的是队列游标，不是累计统计。
    int stepsRun() const { return m_next; }

private:
    void runNext()
    {
        if (!m_running) {
            return;
        }
        if (m_next >= m_steps.size()) {
            m_running = false;
            return;
        }
        const Step step = m_steps.at(m_next++);
        const bool keepGoing = step ? step() : false;
        if (!m_running) {
            return; // step 里调了 cancel()
        }
        if (!keepGoing || m_next >= m_steps.size()) {
            m_running = false;
            return;
        }
        // 下一步重新起表：这一拍让给输入/重绘/计时器。
        m_timer.start();
    }

    QTimer m_timer;
    QVector<Step> m_steps;
    int m_next = 0;
    bool m_running = false;
};

} // namespace jiwei
