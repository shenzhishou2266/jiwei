// 应用级麦克风登记处（票 04）：**一个麦克风，同一时刻只有一个持有者**。
//
// 录音会话与听写会话都在开始前 `claim`、结束/取消/失败/析构第一步 `release`。
// 它跨窗口、跨功能；"另一个窗口正在录"与"正在听写"因此是同一个答案。
//
// 与 `windows/LiveInstances.h` 的分工：活实例表只答"谁活着"（播放模型、录音栏刷新），
// 这里只答"谁持有麦克风"。**"只能有一个"这条策略在这里**，不塞进活实例表。
#pragma once

#include <QObject>

namespace jiwei
{
namespace microphone
{

enum class OwnerKind
{
    None,
    Recording,
    Dictation,
};

class Registry : public QObject
{
    Q_OBJECT

public:
    static Registry &instance();

    /// 抢麦克风。同一个 owner 重复 claim 视为成功（可更新 kind）；别人持有 → false。
    bool claim(const void *owner, OwnerKind kind);
    /// 释放。不是当前 owner 时什么都不做。
    void release(const void *owner);

    const void *owner() const { return m_owner; }
    OwnerKind kind() const { return m_kind; }
    bool isFree() const { return m_owner == nullptr; }

signals:
    /// 持有者或它的 kind 变了（两边的按钮据此灰/亮）。
    void ownerChanged();

private:
    explicit Registry(QObject *parent = nullptr);

    const void *m_owner = nullptr;
    OwnerKind m_kind = OwnerKind::None;
};

} // namespace microphone
} // namespace jiwei
