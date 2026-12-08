// **活实例表**（架构审查候选 6）：一个类型此刻活着的实例有哪些——机制只有这一份。
//
// **播放模型已退役出这张表**（决定票 07）：`MediaPlayback` 住在 `AppContext`，结构上只有
// 一个实例，"先停别处"的循环因此不需要了。现在这张表的使用者只剩录音会话
// （`windows/VoiceRecordSession.h`）：`other` 正在录时这一颗按不下（系统默认麦克风只有一个），
// 而且本会话状态一变，所有活着的会话都要刷一遍自己那一栏（跨窗口的灰 / 亮）。
//
// "应用级"不是修饰：时间线窗可以同时开好几个（目标页右键"时间线"开的是非模态窗），
// 两个窗口各持一个录音会话就能同时开两路采集，而麦克风只有一个。
//
// 为什么是**显式** `add` / `remove` 而不是 RAII 基类：注销的时机有语义——录音会话要求
// **析构的第一步就出表**（随后才做收尾，`cancel()` 会把回调打回来碰一个正在拆的
// 自己：出表在前，那些回调就绕开了它）。RAII 成员的注销发生在"本类型成员都拆完之后"，
// 会把这条次序颠倒过来。少写一行 `remove` 的代价由 `LiveInstancesTest` 盯着。
//
// **策略一概不在这里**："别处在录就不开"是录音会话的判定，留在那个文件里。这张表只答
// 两个问题：活着的有哪些（`all`）、别处是谁（`others`）。`SessionRegistry`（按计时器的键、
// 带互斥策略）与 `DataChange`（单例通知源）都不进这里——它们的语义是有键、有策略，不是
// "活着的有哪些"（ADR-0043）。
#pragma once

#include <QList>

namespace jiwei
{
namespace live_instances
{

/// 这个类型此刻活着的全部实例（按注册顺序）。返回的是**表本身**的引用：广播（把所有实例
/// 刷一遍）直接遍历它。
template <typename T>
inline QList<T *> &all()
{
    static QList<T *> instances;
    return instances;
}

/// 进来了：构造里调一次——**第一件事**（别的成员都还没装好时它就该在表里）。
template <typename T>
inline void add(T *instance)
{
    all<T>().append(instance);
}

/// 走了：析构里调一次，而且是**第一步**（见文件头：出表在前、收尾在后）。
///
/// `removeAll`（与旧那两份实现逐字一致）：一个实例在同一张表里只会有一项，行为不变。
template <typename T>
inline void remove(T *instance)
{
    all<T>().removeAll(instance);
}

/// **别处**：除 `self` 以外活着的实例。"别处是谁"是这张表的一个问题——两个使用者都要问
/// （停别处正在响的 / 别处在不在录），所以收在这里，不再由各调用点自己写 `other != self`
/// （那种过滤写在两处就是同一条判据两份实现）。
///
/// 返回的是拷贝：过滤结果本来就要新建一份，而表只有个位数的实例、调用发生在用户动作上
/// （点一条语音、按一次录音），这份拷贝的代价可以忽略。
template <typename T>
inline QList<T *> others(const T *self)
{
    QList<T *> result;
    for (T *instance : all<T>()) {
        if (instance != self) {
            result.append(instance);
        }
    }
    return result;
}

} // namespace live_instances
} // namespace jiwei
