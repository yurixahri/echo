#ifndef SERVER_USERS_PANEL_H
#define SERVER_USERS_PANEL_H

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QPointer>
#include <QMenu>
#include <QMouseEvent>
#include <QGraphicsOpacityEffect>
#include "functions/user.h"
#include "functions/file.h"
#include "ui/user_info_popup.h"
#include "ui/user_roles_popup.h"
#include "ui/ban_list_popup.h"
#include "utils/theme.h"

struct server_users_panel_t {
    QWidget *widget = nullptr;
    QLabel *title_label = nullptr;
    QPushButton *close_btn = nullptr;
    QScrollArea *scroll = nullptr;
    QWidget *container = nullptr;
    QVBoxLayout *container_layout = nullptr;
    QList<member_item_t> cached_members;
};

inline server_users_panel_t create_server_users_panel(QWidget *parent) {
    server_users_panel_t panel;
    panel.widget = new QWidget(parent);
    panel.widget->setObjectName("server_users_panel");
    panel.widget->setMinimumWidth(200);
    panel.widget->setMaximumWidth(300);

    QVBoxLayout *main_lay = new QVBoxLayout(panel.widget);
    main_lay->setContentsMargins(0, 0, 0, 0);
    main_lay->setSpacing(0);

    // Header (Header bar with Title & Close button)
    QWidget *header = new QWidget(panel.widget);
    header->setObjectName("server_users_header");
    header->setFixedHeight(40);
    QHBoxLayout *h_lay = new QHBoxLayout(header);
    h_lay->setContentsMargins(12, 6, 8, 6);
    h_lay->setSpacing(6);

    panel.title_label = new QLabel("MEMBERS", header);
    panel.title_label->setObjectName("server_users_title");
    h_lay->addWidget(panel.title_label, 1);

    panel.close_btn = new QPushButton("✕", header);
    panel.close_btn->setObjectName("server_users_close_btn");
    panel.close_btn->setCursor(Qt::PointingHandCursor);
    panel.close_btn->setFixedSize(26, 26);
    panel.close_btn->setToolTip("Close panel");
    QWidget *panel_w = panel.widget;
    QObject::connect(panel.close_btn, &QPushButton::clicked, [panel_w]() {
        if (panel_w) panel_w->hide();
        {
            QWriteLocker lk(&config.lock);
            config.show_users_panel = false;
        }
        write_config_async();
    });
    h_lay->addWidget(panel.close_btn, 0);

    main_lay->addWidget(header, 0);

    // Scroll Area
    panel.scroll = new QScrollArea(panel.widget);
    panel.scroll->setObjectName("server_users_scroll");
    panel.scroll->setWidgetResizable(true);
    panel.scroll->setFrameShape(QFrame::NoFrame);
    panel.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    panel.container = new QWidget();
    panel.container_layout = new QVBoxLayout(panel.container);
    panel.container_layout->setContentsMargins(6, 6, 6, 6);
    panel.container_layout->setSpacing(4);
    panel.container_layout->setAlignment(Qt::AlignTop);

    QLabel *loading_lbl = new QLabel("Loading members...", panel.container);
    loading_lbl->setObjectName("popup_muted_lbl");
    panel.container_layout->addWidget(loading_lbl);

    panel.scroll->setWidget(panel.container);
    main_lay->addWidget(panel.scroll, 1);

    return panel;
}

inline void update_server_users_panel_list(server_users_panel_t &panel, const QList<member_item_t> &members, QWidget *popup_anchor) {
    if (!panel.container || !panel.container_layout) return;
    panel.cached_members = members;

    // Clear existing widgets
    while (QLayoutItem *it = panel.container_layout->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }

    if (members.isEmpty()) {
        if (panel.title_label) panel.title_label->setText("MEMBERS (0)");
        QLabel *none_lbl = new QLabel("No members found.", panel.container);
        none_lbl->setObjectName("popup_muted_lbl");
        panel.container_layout->addWidget(none_lbl);
        return;
    }

    // Sort: Online first, then natural alphabetical by name
    QList<member_item_t> sorted = members;
    std::sort(sorted.begin(), sorted.end(), [](const member_item_t &a, const member_item_t &b) {
        if (a.is_online != b.is_online) {
            return a.is_online > b.is_online;
        }
        return natural_sort_less_than(a.name, b.name);
    });

    int online_count = 0;
    int offline_count = 0;
    for (const auto &m : sorted) {
        if (m.is_online) ++online_count;
        else ++offline_count;
    }

    if (panel.title_label) {
        panel.title_label->setText(QString("Users — %1").arg(sorted.size()));
    }

    QString default_avt_path = QCoreApplication::applicationDirPath() + "/assets/defaults/user.png";
    QPixmap def_p(default_avt_path);

    auto render_card = [&](const member_item_t &m) {
        QWidget *card = new QWidget(panel.container);
        card->setObjectName("server_users_card");
        card->setCursor(Qt::PointingHandCursor);

        QHBoxLayout *c_lay = new QHBoxLayout(card);
        c_lay->setContentsMargins(6, 4, 6, 4);
        c_lay->setSpacing(8);
        c_lay->setAlignment(Qt::AlignVCenter);

        // Avatar
        QLabel *avt_lbl = new QLabel(card);
        avt_lbl->setObjectName("server_users_avt");
        avt_lbl->setStyleSheet("QLabel#server_users_avt { background: transparent; }");
        avt_lbl->setFixedSize(32, 32);
        avt_lbl->setCursor(Qt::PointingHandCursor);

        QPixmap p = def_p;
        if (!m.avatar.isEmpty() && runtime_avatar_pixmaps.contains(m.avatar)) {
            QPixmap loaded = runtime_avatar_pixmaps.value(m.avatar);
            if (!loaded.isNull()) p = loaded;
        } else if (!m.avatar.isEmpty()) {
            user_request_file_download(0, m.avatar, 0);
        }
        avt_lbl->setPixmap(crop_avatar_cover(p, QSize(32, 32), 16));
        avt_lbl->setProperty("avatar_path", m.avatar);
        avt_lbl->setToolTip(QString("Click to view %1's avatar").arg(m.name));

        class PanelAvtFilter : public QObject {
        public:
            QString avt_path;
            QString uname;
            explicit PanelAvtFilter(const QString &a, const QString &n, QObject *parent = nullptr)
                : QObject(parent), avt_path(a), uname(n) {}
        protected:
            bool eventFilter(QObject *obj, QEvent *event) override {
                if (event->type() == QEvent::MouseButtonPress) {
                    QMouseEvent *me = static_cast<QMouseEvent*>(event);
                    if (me->button() == Qt::LeftButton) {
                        view_avatar_full(avt_path, uname);
                        return true;
                    }
                }
                return QObject::eventFilter(obj, event);
            }
        };
        avt_lbl->installEventFilter(new PanelAvtFilter(m.avatar, m.name, avt_lbl));
        c_lay->addWidget(avt_lbl, 0);

        // Name + Admin column
        QVBoxLayout *name_col = new QVBoxLayout();
        name_col->setSpacing(1);
        name_col->setContentsMargins(0, 0, 0, 0);
        name_col->setAlignment(Qt::AlignVCenter);

        QLabel *name_lbl = new QLabel(m.name, card);
        name_lbl->setObjectName("role_name_lbl");
        name_lbl->setCursor(Qt::PointingHandCursor);
        name_col->addWidget(name_lbl);

        QLabel *admin_lbl = nullptr;
        if (m.is_admin) {
            admin_lbl = new QLabel("⭐ Admin", card);
            admin_lbl->setObjectName("member_status_admin");
            name_col->addWidget(admin_lbl);
        }

        c_lay->addLayout(name_col, 1);

        // Offline members: 40% opacity for avatar, name, and badge
        if (!m.is_online) {
            QGraphicsOpacityEffect *avt_op = new QGraphicsOpacityEffect(avt_lbl);
            avt_op->setOpacity(0.4);
            avt_lbl->setGraphicsEffect(avt_op);

            QGraphicsOpacityEffect *name_op = new QGraphicsOpacityEffect(name_lbl);
            name_op->setOpacity(0.4);
            name_lbl->setGraphicsEffect(name_op);

            if (admin_lbl) {
                QGraphicsOpacityEffect *admin_op = new QGraphicsOpacityEffect(admin_lbl);
                admin_op->setOpacity(0.4);
                admin_lbl->setGraphicsEffect(admin_op);
            }
        }

        uint64_t target_user_id = m.id;
        QString target_name = m.name;
        QString target_avt = m.avatar;

        auto open_profile = [popup_anchor, target_user_id, target_name, target_avt]() {
            open_user_info_popup(popup_anchor, target_user_id, target_name, target_avt);
        };

        auto open_user_roles = [popup_anchor, target_user_id, target_name]() {
            open_user_roles_popup(popup_anchor, target_user_id, target_name);
        };

        // Left-click anywhere on the user card (outside avatar) to quick-open profile
        class PanelCardClickFilter : public QObject {
        public:
            std::function<void()> on_click;
            explicit PanelCardClickFilter(std::function<void()> cb, QObject *parent = nullptr)
                : QObject(parent), on_click(std::move(cb)) {}
        protected:
            bool eventFilter(QObject *obj, QEvent *event) override {
                if (event->type() == QEvent::MouseButtonRelease) {
                    QMouseEvent *me = static_cast<QMouseEvent*>(event);
                    if (me->button() == Qt::LeftButton && on_click) {
                        on_click();
                        return true;
                    }
                }
                return QObject::eventFilter(obj, event);
            }
        };
        card->installEventFilter(new PanelCardClickFilter(open_profile, card));

        bool target_is_admin = m.is_admin;
        // Context menu
        card->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(card, &QWidget::customContextMenuRequested, [card, popup_anchor, target_user_id, target_name, target_is_admin, open_profile, open_user_roles](const QPoint &pos) {
            QMenu menu(card);
            menu.setObjectName("chat_context_menu");
            QAction *prof_act = menu.addAction(QString("View Profile: %1").arg(target_name));
            QAction *roles_act = menu.addAction(QString("Roles: %1").arg(target_name));
            QObject::connect(prof_act, &QAction::triggered, open_profile);
            QObject::connect(roles_act, &QAction::triggered, open_user_roles);
            if (target_user_id != client.user_id) {
                QAction *poke_act = menu.addAction(QString("Poke %1").arg(target_name));
                QObject::connect(poke_act, &QAction::triggered, [target_user_id]() {
                    user_poke_member(target_user_id);
                });
                if ((client.is_admin || client.can_ban) && !target_is_admin) {
                    menu.addSeparator();
                    QAction *ban_act = menu.addAction(QString("Ban %1...").arg(target_name));
                    QObject::connect(ban_act, &QAction::triggered, [popup_anchor, target_user_id, target_name]() {
                        open_ban_user_popup(popup_anchor, target_user_id, target_name);
                    });
                }
                if (client.is_admin && !target_is_admin) {
                    QAction *del_act = menu.addAction(QString("Delete User: %1...").arg(target_name));
                    QObject::connect(del_act, &QAction::triggered, [popup_anchor, target_user_id, target_name]() {
                        open_delete_user_popup(popup_anchor, target_user_id, target_name);
                    });
                }
            }
            menu.exec(card->mapToGlobal(pos));
        });

        panel.container_layout->addWidget(card);
    };

    // Render ONLINE section
    if (online_count > 0) {
        QLabel *on_sec_lbl = new QLabel(QString("Online — %1").arg(online_count), panel.container);
        on_sec_lbl->setObjectName("server_users_section_title");
        panel.container_layout->addWidget(on_sec_lbl);
        for (const auto &m : sorted) {
            if (m.is_online) render_card(m);
        }
    }

    // Render OFFLINE section
    if (offline_count > 0) {
        QLabel *off_sec_lbl = new QLabel(QString("Offline — %1").arg(offline_count), panel.container);
        off_sec_lbl->setObjectName("server_users_section_title");
        panel.container_layout->addWidget(off_sec_lbl);
        for (const auto &m : sorted) {
            if (!m.is_online) render_card(m);
        }
    }
}

inline void update_server_users_panel_avatars(server_users_panel_t &panel, const QString &avt_path) {
    if (!panel.container || avt_path.isEmpty()) return;
    if (!runtime_avatar_pixmaps.contains(avt_path)) return;
    QPixmap loaded = runtime_avatar_pixmaps.value(avt_path);
    if (loaded.isNull()) return;
    QPixmap cropped = crop_avatar_cover(loaded, QSize(32, 32), 16);
    for (QLabel *lbl : panel.container->findChildren<QLabel*>()) {
        if (lbl->property("avatar_path").toString() == avt_path) {
            lbl->setPixmap(cropped);
        }
    }
}

#endif // SERVER_USERS_PANEL_H
