// 目标行数据：FFI 查询结果到 Qt 卡片的桥接结构。
#pragma once

#include <QString>
#include <QVector>

namespace jiwei
{

/// 右键"修改父目标"菜单候选（递归子菜单）。
struct GoalMenuOption
{
    QString id;
    QString displayName;
    int depth = 0;
};

struct GoalRow
{
    QString id;
    QString title;
    QString displayTitle; // 重名去重后的显示名（目标显示名逻辑；空则用 title）
    int status = 0;      // 0=进行中 1=已完成 2=已失败 3=已搁置
    int goalType = 0;    // 0=长期 1=短期 2=重复
    int depth = 0;
    int elapsedSeconds = 0;
    int elapsedWithChildren = 0;
    bool showParentRef = false;
    QString parentId;
    QString parentTitle; // "隶属于"标签（状态 tab 下独立展示的子目标）
    bool hasChildren = false;
    bool isRecurring = false;
    int recurringCount = 0;
    qint64 createdAtEpoch = 0; // 创建时间（epoch 秒；重名去重与详情窗展示用）
    // 挂靠候选（"修改父目标"菜单）不随行携带：数据量随 O(N²) 增长，改为右键
    // 菜单打开时由页面惰性构建（见 GoalsPage::parentOptionsFor）
};

} // namespace jiwei
