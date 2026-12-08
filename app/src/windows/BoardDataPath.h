// 板窗与“当前数据目录”的绑定：换目录前先问旧板能不能留下（ADR-0165）。
//
// 这里只放**状态与一次验证/提交**，不碰 BoardStore、不碰文档、不弹窗——
// 因此板窗的换目录守卫可以在不建窗口的测试里被钉住。窗口负责另外两件事：
//   1. `prepareLeaving()` 返回 true 之后，才让 AppContext 推进路径；
//   2. `commitDataPath()` 之后按新路径重载板文件。
//
// 为什么“存旧板”放在**验证阶段**而不是重绑阶段：`AppContext::applyDataPath()` 会先问遍
// 所有窗口，任何一家说“不能离开”就整次不切；旧板必须在那之前已经安全落盘，否则重绑阶段
// 才发现存不进去就晚了——上下文已经推进到新目录。`oldBoardSaved()` 让重绑阶段知道
// “守卫已经存过”，于是不会保存第二次。
#pragma once

#include <QString>

#include <functional>

namespace jiwei
{
namespace board_data_path
{

class Binding
{
public:
    explicit Binding(const QString &path = QString())
        : m_path(path)
    {
    }

    const QString &path() const { return m_path; }
    bool matches(const QString &current) const { return m_path == current; }

    /// 换目录前的验证：有旧板就 `saveNow()` 一次，成功才记下“已存过”。
    /// 返回 false = 这一次不切；调用方不得改绑定、不得重载文档。
    bool prepareLeaving(bool loaded, bool discardOnClose,
                        const std::function<bool()> &saveNow)
    {
        if (!loaded || discardOnClose) {
            // 没有要保存的旧板（新板 / 已明确放弃）：验证直接通过。
            m_oldBoardSaved = true;
            return true;
        }
        if (!saveNow()) {
            m_oldBoardSaved = false;
            return false;
        }
        m_oldBoardSaved = true;
        return true;
    }

    /// 守卫已经为这次切换存过旧板：重绑时不要再存第二次。
    bool oldBoardSaved() const { return m_oldBoardSaved; }

    /// 提交到新目录。返回 false = 路径没变（no-op），调用方不必重载。
    bool commit(const QString &newPath)
    {
        m_oldBoardSaved = false;
        if (newPath.isEmpty() || newPath == m_path) {
            return false;
        }
        m_path = newPath;
        return true;
    }

private:
    QString m_path;
    bool m_oldBoardSaved = false;
};

} // namespace board_data_path
} // namespace jiwei
