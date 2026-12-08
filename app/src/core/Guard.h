// FFI 守卫：把「拿到的 C 资源什么时候归还」变成类型的事，而不是每个调用点各记一遍。
//
// 此前本工程有 **5 种**归还写法并存：
//   1. `FfiStr`（GoalRepository.h）—— 只包 char*；
//   2. `HandleGuard`（Settings.cpp）—— 只包 settings 句柄，私有；
//   3. `FlatGoalsGuard` / `GoalsGuard`（GoalRepository.h）—— 目标两族句柄；
//   4. 局部 `takeString` lambda —— Settings.cpp 一份，TimelineWindow 又重写一份；
//   5. 裸调用 —— `jiwei_string_free(newId)` / `jiwei_stats_free(stats)` /
//      `jiwei_timeline_free(timeline)` / `jiwei_report_free(handle)` 散在页面里。
//
// 第 5 种是最容易出事的一类：`ReportWindow::clearReportCache()` 的注释专门写了
// 「句柄是不透明类型（Rust 侧 Box），必须走 FFI 的 free，用 delete 是未定义行为
// （堆破坏，表现为点几次导航后崩溃）」——这条约束此前只写在注释里，没有任何东西挡住误用。
//
// 两个守卫统一到这里，**页面里不再出现任何 bare free**：
//   - `FfiString`：包 `char*`（FFI 返回的堆串），析构 `jiwei_string_free`；
//   - `HandleGuard<Free>`：包不透明句柄，`Free` 是释放函数（模板参数就是"这个句柄怎么还"）。
//
// 注意：**借用指针不要包**。批次 ABI 下发的行结构里，字符串字段指向句柄内部、
// 随句柄存活（见 `FlatGoalsGuard::rows()` 的约定），包进守卫会重复释放。
#pragma once

#include <QString>
#include <QVector>

#include <functional>
#include <type_traits>
#include <utility>

#include "jiwei_ffi.h"

namespace jiwei
{

/// FFI 堆串守卫：析构时 `jiwei_string_free`。
///
/// 三个状态要分清（调用方此前只能靠 `!= nullptr` 猜）：
///   - 未赋值 / 已 `take()` → `isNull()` 为真、`value()` 为空串；
///   - 拿到空串 → `isNull()` 为假、`value()` 为空串（**与"没拿到"不同**，
///     例如 `jiwei_timeline_attachments` 的空串表示"这行没有附件"）；
///   - 拿到内容 → `value()` 即内容。
class FfiString
{
public:
    FfiString() = default;
    explicit FfiString(char *text) : m_text(text) {}

    ~FfiString() { reset(); }

    FfiString(const FfiString &) = delete;
    FfiString &operator=(const FfiString &) = delete;

    FfiString(FfiString &&other) noexcept : m_text(std::exchange(other.m_text, nullptr)) {}
    FfiString &operator=(FfiString &&other) noexcept
    {
        if (this != &other) {
            reset();
            m_text = std::exchange(other.m_text, nullptr);
        }
        return *this;
    }

    bool isNull() const { return m_text == nullptr; }
    explicit operator bool() const { return m_text != nullptr; }

    const char *raw() const { return m_text; }

    /// 转 QString（UTF-8）；未持有时返回空串。
    QString value() const { return m_text != nullptr ? QString::fromUtf8(m_text) : QString(); }

    /// 交出所有权（此后本对象不再释放）。需要把 `char*` 交给另一个守卫时用。
    char *take() { return std::exchange(m_text, nullptr); }

    void reset()
    {
        if (m_text != nullptr) {
            jiwei_string_free(m_text);
            m_text = nullptr;
        }
    }

private:
    char *m_text = nullptr;
};

/// 从释放函数的签名里取出句柄类型。
///
/// 不能写 `decltype(Free(nullptr))`：`nullptr` 在**未求值**语境里也不是句柄指针类型，
/// 那句直接就"void 不能用作函数参数"地编译不过（实测）。函数签名里本来就有类型，
/// 从那里取即可。
template <typename Fn>
struct FreeTarget;

template <typename Handle, typename... Rest>
struct FreeTarget<void (*)(Handle, Rest...)>
{
    using type = Handle;
};

template <auto Free>
using FreeTargetT = typename FreeTarget<decltype(Free)>::type;

/// 不透明句柄守卫：析构时调用 `Free(handle)`。
///
/// 句柄类型由 `Free` 的签名推出，所以调用方只写释放函数：
/// @code
/// jiwei::HandleGuard goals(jiwei_goals_load(path), jiwei_goals_free);
/// jiwei::HandleGuard<jiwei_settings_free> settings(jiwei_settings_load(path));
/// @endcode
/// `Free` 为空指针时什么都不做（"这次没拿到"就构造一个空的守卫）。
template <auto Free>
class HandleGuard
{
public:
    using HandleType = FreeTargetT<Free>;

    HandleGuard() = default;
    explicit HandleGuard(HandleType handle) : m_handle(handle) {}

    ~HandleGuard() { reset(); }

    HandleGuard(const HandleGuard &) = delete;
    HandleGuard &operator=(const HandleGuard &) = delete;

    HandleGuard(HandleGuard &&other) noexcept
        : m_handle(std::exchange(other.m_handle, nullptr))
    {
    }
    HandleGuard &operator=(HandleGuard &&other) noexcept
    {
        if (this != &other) {
            reset();
            m_handle = std::exchange(other.m_handle, nullptr);
        }
        return *this;
    }

    explicit operator bool() const { return m_handle != nullptr; }
    bool isNull() const { return m_handle == nullptr; }
    HandleType get() const { return m_handle; }

    /// 交出所有权（此后本对象不再释放）。句柄要长期持有（如报表窗的区间缓存）时用。
    HandleType release() { return std::exchange(m_handle, nullptr); }

    void reset()
    {
        if (m_handle != nullptr) {
            Free(m_handle);
            m_handle = nullptr;
        }
    }

private:
    HandleType m_handle = nullptr;
};

/// 句柄守护的别名：`GoalsGuard` / `FlatGoalsGuard` 这些名字在调用点已经用惯，
/// 各自包一层会又变成"好几套形状"，所以统一用 `HandleGuard<free>` 直写。
using GoalsGuard = HandleGuard<jiwei_goals_free>;

/// 扁平行句柄的守卫。
///
/// 这里**必须**是一个 `HandleGuard` 子类，不能是别名：批次接口的读法（先问总数、
/// 再按容量取回整批行指针）此前是 `FlatGoalsGuard::rows()` 的方法，别名会把这个
/// 位置挤掉——调用点就得自己写两段调用 + resize，正是要消灭的东西。
class FlatGoalsGuard : public HandleGuard<jiwei_flat_free>
{
public:
    using HandleGuard::HandleGuard;

    /// 一次取回全部行指针（`jiwei_flat_goals_batch` 的"先问大小再取数"两段）。
    ///
    /// 行内容经这一条批次 FFI 调用取回，不再有逐字段 getter；返回的行指针指向句柄
    /// 内部固定地址，**在本守卫存活期间有效**，所以不要把它存到守卫之外。
    /// 行里的字符串字段同样是借用指针，**不要** `jiwei_string_free`。
    QVector<const jiwei_flat_goal_row_t *> rows() const
    {
        QVector<const jiwei_flat_goal_row_t *> result;
        if (isNull()) {
            return result;
        }
        const int total = jiwei_flat_goals_batch(get(), nullptr, 0);
        if (total <= 0) {
            return result;
        }
        result.resize(total);
        const int written = jiwei_flat_goals_batch(get(), result.data(), total);
        if (written != total) {
            result.resize(qMax(0, written));
        }
        return result;
    }
};

} // namespace jiwei
