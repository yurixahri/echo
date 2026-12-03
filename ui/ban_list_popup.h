#ifndef BAN_LIST_POPUP_H
#define BAN_LIST_POPUP_H

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QDateTime>
#include <QPointer>
#include <functional>
#include "functions/user.h"
#include "ui/popup.h"
#include "utils/theme.h"

inline QPopup* open_ban_user_popup(
    QWidget *parent,
    uint64_t target_user_id,
    const QString &target_name,
    std::function<void()> on_banned = nullptr,
    int gap_x = 24,
    int gap_y = 24)
{
    if (!parent || target_user_id == 0) return nullptr;

    QVBoxLayout *layout = new QVBoxLayout();
    layout->setSpacing(10);
    layout->setContentsMargins(16, 16, 16, 16);

    QLabel *title_lbl = new QLabel("Ban User");
    title_lbl->setObjectName("popup_title");
    title_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(title_lbl);

    QLabel *desc_lbl = new QLabel(
        QString("Ban <b>%1</b> from this server? They will be disconnected immediately and blocked from reconnecting.")
            .arg(target_name.toHtmlEscaped()));
    desc_lbl->setObjectName("popup_muted_lbl");
    desc_lbl->setWordWrap(true);
    desc_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(desc_lbl);

    QLabel *reason_lbl = new QLabel("Reason (optional)");
    reason_lbl->setObjectName("popup_muted_lbl");
    layout->addWidget(reason_lbl);

    QLineEdit *reason_input = new QLineEdit();
    reason_input->setPlaceholderText("Enter ban reason...");
    reason_input->setFixedHeight(32);
    layout->addWidget(reason_input);

    QHBoxLayout *btn_row = new QHBoxLayout();
    btn_row->setSpacing(8);

    QPushButton *cancel_btn = new QPushButton("Cancel");
    cancel_btn->setObjectName("popup_close_btn");
    cancel_btn->setCursor(Qt::PointingHandCursor);
    cancel_btn->setFixedHeight(30);

    QPushButton *confirm_btn = new QPushButton("Ban User");
    confirm_btn->setCursor(Qt::PointingHandCursor);
    confirm_btn->setFixedHeight(30);
    QColor close_col(global_theme.close.isEmpty() ? "#d13535" : global_theme.close);
    confirm_btn->setStyleSheet(QString(
        "QPushButton { background-color: %1; color: #ffffff; border: 1px solid %1; border-radius: 6px; padding: 0 12px; font-weight: 600; }"
        "QPushButton:hover { background-color: %2; border-color: %2; }"
        "QPushButton:pressed { background-color: %3; }"
    ).arg(close_col.name(), close_col.darker(115).name(), close_col.darker(130).name()));

    btn_row->addWidget(cancel_btn, 1);
    btn_row->addWidget(confirm_btn, 1);
    layout->addLayout(btn_row);

    QPopup *popup = new QPopup(parent, gap_x, gap_y);
    popup->setStyleSheet(get_popup_qss(theme_path));
    popup->set_panel_width(340, 420);
    popup->panel->setLayout(layout);

    QPointer<QPopup> popup_ptr(popup);
    QPointer<QLineEdit> reason_ptr(reason_input);
    auto do_ban = [popup_ptr, reason_ptr, target_user_id, on_banned]() {
        QString reason = reason_ptr ? reason_ptr->text().trimmed() : "";
        user_ban_member(target_user_id, reason);
        if (on_banned) on_banned();
        if (popup_ptr) popup_ptr->deleteLater();
    };

    QObject::connect(cancel_btn, &QPushButton::clicked, popup, &QObject::deleteLater);
    QObject::connect(confirm_btn, &QPushButton::clicked, popup, do_ban);
    QObject::connect(reason_input, &QLineEdit::returnPressed, popup, do_ban);

    popup->raise();
    popup->show();
    reason_input->setFocus();
    return popup;
}

inline QPopup* open_delete_user_popup(
    QWidget *parent,
    uint64_t target_user_id,
    const QString &target_name,
    std::function<void()> on_deleted = nullptr,
    int gap_x = 24,
    int gap_y = 24)
{
    if (!parent || target_user_id == 0) return nullptr;

    QVBoxLayout *layout = new QVBoxLayout();
    layout->setSpacing(10);
    layout->setContentsMargins(16, 16, 16, 16);

    QLabel *title_lbl = new QLabel("Delete User");
    title_lbl->setObjectName("popup_title");
    title_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(title_lbl);

    QLabel *desc_lbl = new QLabel(
        QString("Permanently delete <b>%1</b> from the database?<br><br>"
                "This will cascade-delete all of their <b>messages, roles, bans, avatar, and uploaded files/images/videos</b>. "
                "This action cannot be undone.")
            .arg(target_name.toHtmlEscaped()));
    desc_lbl->setObjectName("popup_muted_lbl");
    desc_lbl->setWordWrap(true);
    desc_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(desc_lbl);

    QHBoxLayout *btn_row = new QHBoxLayout();
    btn_row->setSpacing(8);

    QPushButton *cancel_btn = new QPushButton("Cancel");
    cancel_btn->setObjectName("popup_close_btn");
    cancel_btn->setCursor(Qt::PointingHandCursor);
    cancel_btn->setFixedHeight(30);

    QPushButton *confirm_btn = new QPushButton("Delete Permanently");
    confirm_btn->setCursor(Qt::PointingHandCursor);
    confirm_btn->setFixedHeight(30);
    QColor close_col(global_theme.close.isEmpty() ? "#d13535" : global_theme.close);
    confirm_btn->setStyleSheet(QString(
        "QPushButton { background-color: %1; color: #ffffff; border: 1px solid %1; border-radius: 6px; padding: 0 12px; font-weight: 600; }"
        "QPushButton:hover { background-color: %2; border-color: %2; }"
        "QPushButton:pressed { background-color: %3; }"
    ).arg(close_col.name(), close_col.darker(115).name(), close_col.darker(130).name()));

    btn_row->addWidget(cancel_btn, 1);
    btn_row->addWidget(confirm_btn, 1);
    layout->addLayout(btn_row);

    QPopup *popup = new QPopup(parent, gap_x, gap_y);
    popup->setStyleSheet(get_popup_qss(theme_path));
    popup->set_panel_width(350, 440);
    popup->panel->setLayout(layout);

    QPointer<QPopup> popup_ptr(popup);
    QObject::connect(cancel_btn, &QPushButton::clicked, popup, &QObject::deleteLater);
    QObject::connect(confirm_btn, &QPushButton::clicked, popup, [popup_ptr, target_user_id, on_deleted]() {
        user_delete_member(target_user_id);
        if (on_deleted) on_deleted();
        if (popup_ptr) popup_ptr->deleteLater();
    });

    popup->raise();
    popup->show();
    return popup;
}

inline QPopup* open_ban_list_popup(QWidget *parent, int gap_x = 20, int gap_y = 24) {
    if (!parent) return nullptr;

    QVBoxLayout *layout = new QVBoxLayout();
    layout->setSpacing(10);
    layout->setContentsMargins(16, 16, 16, 16);

    QLabel *title_lbl = new QLabel("Banned Users");
    title_lbl->setObjectName("popup_title");
    title_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(title_lbl);

    QLabel *hint_lbl = new QLabel("Banned accounts are blocked from reconnecting until their ban is lifted.");
    hint_lbl->setObjectName("popup_muted_lbl");
    hint_lbl->setWordWrap(true);
    hint_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint_lbl);

    QScrollArea *scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFixedHeight(260);
    scroll->setObjectName("ban_list_scroll");
    scroll->setStyleSheet(QString(
        "QScrollArea#ban_list_scroll { background: %1; border: 1px solid %2; border-radius: 6px; }"
    ).arg(global_theme.background, global_theme.border));

    QWidget *list_container = new QWidget();
    list_container->setObjectName("ban_list_container");
    list_container->setStyleSheet(QString("QWidget#ban_list_container { background: %1; }").arg(global_theme.background));
    QVBoxLayout *list_lay = new QVBoxLayout(list_container);
    list_lay->setContentsMargins(8, 8, 8, 8);
    list_lay->setSpacing(6);
    list_lay->setAlignment(Qt::AlignTop);

    QLabel *loading_lbl = new QLabel("Loading ban list...", list_container);
    loading_lbl->setObjectName("popup_muted_lbl");
    loading_lbl->setAlignment(Qt::AlignCenter);
    list_lay->addWidget(loading_lbl);

    scroll->setWidget(list_container);
    layout->addWidget(scroll);

    QHBoxLayout *btn_row = new QHBoxLayout();
    btn_row->setSpacing(8);

    QPushButton *refresh_btn = new QPushButton("Refresh");
    refresh_btn->setObjectName("popup_secondary_btn");
    refresh_btn->setCursor(Qt::PointingHandCursor);
    refresh_btn->setFixedHeight(30);

    QPushButton *close_btn = new QPushButton("Close");
    close_btn->setObjectName("popup_close_btn");
    close_btn->setCursor(Qt::PointingHandCursor);
    close_btn->setFixedHeight(30);

    btn_row->addWidget(refresh_btn);
    btn_row->addWidget(close_btn);
    layout->addLayout(btn_row);

    QPopup *popup = new QPopup(parent, gap_x, gap_y);
    popup->setStyleSheet(get_popup_qss(theme_path));
    popup->set_panel_width(420, 520);
    popup->panel->setLayout(layout);

    QPointer<QWidget> container_ptr(list_container);
    QPointer<QVBoxLayout> lay_ptr(list_lay);

    auto prev_cb = on_ban_list_received;
    on_ban_list_received = [container_ptr, lay_ptr](const QList<ban_item_t> &bans) {
        if (!container_ptr || !lay_ptr) return;

        while (QLayoutItem *it = lay_ptr->takeAt(0)) {
            if (it->widget()) it->widget()->deleteLater();
            delete it;
        }

        if (bans.isEmpty()) {
            QLabel *empty = new QLabel("No banned users.", container_ptr);
            empty->setObjectName("popup_muted_lbl");
            empty->setAlignment(Qt::AlignCenter);
            lay_ptr->addWidget(empty);
            return;
        }

        QColor prim_col(global_theme.primary);
        QColor prim_hover = prim_col.lighter(110);
        if (prim_col.lightness() > 160) prim_hover = prim_col.darker(112);

        for (const ban_item_t &b : bans) {
            QWidget *row = new QWidget(container_ptr);
            row->setObjectName("ban_row");
            row->setStyleSheet(QString(
                "QWidget#ban_row { background: %1; border: 1px solid %2; border-radius: 6px; }"
            ).arg(global_theme.secondary, global_theme.border));
            QHBoxLayout *rlay = new QHBoxLayout(row);
            rlay->setContentsMargins(10, 8, 10, 8);
            rlay->setSpacing(8);

            QVBoxLayout *info_col = new QVBoxLayout();
            info_col->setContentsMargins(0, 0, 0, 0);
            info_col->setSpacing(2);

            QLabel *name_lbl = new QLabel(b.name.isEmpty() ? QString("User #%1").arg(b.user_id) : b.name, row);
            name_lbl->setStyleSheet(QString("background: transparent; border: none; font-weight: 600; color: %1;").arg(global_theme.foreground));
            info_col->addWidget(name_lbl);

            QString date_str = (b.banned_at > 0)
                ? QDateTime::fromSecsSinceEpoch(b.banned_at).toString("yyyy-MM-dd HH:mm")
                : "";
            QString detail = b.reason.isEmpty() ? "No reason provided" : b.reason;
            if (!date_str.isEmpty()) detail += "  •  " + date_str;

            QLabel *detail_lbl = new QLabel(detail, row);
            detail_lbl->setWordWrap(true);
            detail_lbl->setStyleSheet(QString("background: transparent; border: none; font-size: 11px; color: %1;").arg(global_theme.muted_foreground));
            info_col->addWidget(detail_lbl);

            rlay->addLayout(info_col, 1);

            QPushButton *unban_btn = new QPushButton("Lift Ban", row);
            unban_btn->setObjectName("popup_primary_btn");
            unban_btn->setCursor(Qt::PointingHandCursor);
            unban_btn->setFixedSize(82, 28);
            unban_btn->setStyleSheet(QString(
                "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; font-weight: 600; padding: 0 10px; }"
                "QPushButton:hover { background-color: %3; }"
                "QPushButton:disabled { opacity: 0.6; }"
            ).arg(prim_col.name(), global_theme.primary_foreground, prim_hover.name()));
            uint64_t uid = b.user_id;
            QPointer<QPushButton> btn_ptr(unban_btn);
            QObject::connect(unban_btn, &QPushButton::clicked, [uid, btn_ptr]() {
                if (btn_ptr) {
                    btn_ptr->setEnabled(false);
                    btn_ptr->setText("...");
                }
                user_unban_member(uid);
            });
            rlay->addWidget(unban_btn, 0, Qt::AlignVCenter);

            lay_ptr->addWidget(row);
        }
    };

    QObject::connect(refresh_btn, &QPushButton::clicked, []() {
        user_request_ban_list();
    });
    QObject::connect(close_btn, &QPushButton::clicked, popup, &QObject::deleteLater);
    QObject::connect(popup, &QObject::destroyed, [prev_cb]() {
        on_ban_list_received = prev_cb;
    });

    user_request_ban_list();

    popup->raise();
    popup->show();
    return popup;
}

#endif // BAN_LIST_POPUP_H
