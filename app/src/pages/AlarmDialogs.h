// 闹钟页的两扇模态对话框：
//   - AlarmEditDialog：420px；三档时间滚轮 + 标签 / 提示音 / 启用三行属性；Enter 保存、Esc 取消。
//     删除只走列表行悬停的垃圾桶，编辑页不再放删除。
//   - PageSettingsDialog：380px；新增 / 改名 / 删除共用；最后一页的删除禁用并写明；
//     删除还会再确认（带页内条数）。
//
// 两扇窗都只回"用户填了什么 / 要不要删"，不碰仓库：写事务与失败提示由 AlarmPage 负责。
#pragma once

#include <QDialog>
#include <QString>

#include "controls/MiniSwitch.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QKeyEvent;

namespace jiwei
{

struct Alarm;
class TimeWheelPicker;

class AlarmEditDialog : public QDialog
{
    Q_OBJECT

public:
    /// `existing == nullptr` = 新增。
    explicit AlarmEditDialog(const Alarm *existing, QWidget *parent = nullptr);

    QString time() const;
    QString label() const;
    QString sound() const;
    bool enabled() const;

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void chooseSound();

    bool m_editing = false;
    TimeWheelPicker *m_picker = nullptr;
    QLineEdit *m_label = nullptr;
    QPushButton *m_soundButton = nullptr;
    QString m_sound;
    MiniSwitch *m_enabled = nullptr;
};

class PageSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    /// `editing == false` = 新增页；此时不显示「删除此页」。
    PageSettingsDialog(const QString &pageName, int alarmCount, bool canDelete, bool editing,
                       QWidget *parent = nullptr);

    /// 去掉首尾空白后的页名（非空由保存按钮的启用状态与核心共同保证）。
    QString pageName() const;
    /// 说明行换成核心给的校验错误（页名空 / 重名 / 超长）；对话框不关闭。
    void setExplanation(const QString &text);
    bool deleted() const { return m_deleted; }

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void confirmDelete();

    QString m_pageName; ///< 仓库快照里的原页名（删除确认只认它，不认输入框）
    int m_alarmCount = 0;
    bool m_editing = false;
    bool m_deleted = false;
    QLineEdit *m_name = nullptr;
    QPushButton *m_save = nullptr;
    QLabel *m_explanation = nullptr;
};

} // namespace jiwei
