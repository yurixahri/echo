#ifndef STREAM_PICKER_POPUP_H
#define STREAM_PICKER_POPUP_H

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QListWidget>
#include <QComboBox>
#include <QCheckBox>
#include <QPointer>
#include "functions/stream.h"
#include "ui/popup.h"
#include "utils/theme.h"

inline QPopup* open_stream_picker_popup(QWidget *parent) {
    if (!parent) return nullptr;

    QVBoxLayout *layout = new QVBoxLayout();
    layout->setSpacing(10);
    layout->setContentsMargins(16, 16, 16, 16);

    QLabel *title_lbl = new QLabel("Start Live Stream");
    title_lbl->setObjectName("popup_title");
    title_lbl->setAlignment(Qt::AlignCenter);
    layout->addWidget(title_lbl);

    // Source category tabs
    QHBoxLayout *tab_row = new QHBoxLayout();
    tab_row->setSpacing(6);

    QPushButton *tab_screen = new QPushButton("Screen");
    QPushButton *tab_window = new QPushButton("Application");
    QPushButton *tab_camera = new QPushButton("Camera");
    QPushButton *refresh_btn = new QPushButton("↻");
    refresh_btn->setFixedSize(32, 30);
    refresh_btn->setToolTip("Refresh sources");

    for (QPushButton *b : {tab_screen, tab_window, tab_camera, refresh_btn}) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedHeight(30);
    }

    tab_row->addWidget(tab_screen, 1);
    tab_row->addWidget(tab_window, 1);
    tab_row->addWidget(tab_camera, 1);
    tab_row->addWidget(refresh_btn, 0);
    layout->addLayout(tab_row);

    QListWidget *source_list = new QListWidget();
    source_list->setFixedHeight(190);
    source_list->setStyleSheet(QString(
        "QListWidget { background: %1; border: 1px solid %2; border-radius: 6px; padding: 4px; color: %3; }"
        "QListWidget::item { padding: 7px 10px; border-radius: 4px; }"
        "QListWidget::item:selected { background: %4; color: %5; }"
        "QListWidget::item:hover:!selected { background: %6; }"
    ).arg(global_theme.background, global_theme.border, global_theme.foreground,
          global_theme.primary, global_theme.primary_foreground, global_theme.accent));
    layout->addWidget(source_list);

    // Quality settings row
    QHBoxLayout *opts_row = new QHBoxLayout();
    opts_row->setSpacing(8);

    auto make_combo_col = [](const QString &label_text, QComboBox **out_cb) -> QVBoxLayout* {
        QVBoxLayout *col = new QVBoxLayout();
        col->setSpacing(3);
        QLabel *lbl = new QLabel(label_text);
        lbl->setObjectName("popup_muted_lbl");
        QComboBox *cb = new QComboBox();
        cb->setFixedHeight(30);
        col->addWidget(lbl);
        col->addWidget(cb);
        *out_cb = cb;
        return col;
    };

    QComboBox *res_cb = nullptr;
    QComboBox *fps_cb = nullptr;
    QComboBox *br_cb = nullptr;

    opts_row->addLayout(make_combo_col("Resolution", &res_cb), 1);
    opts_row->addLayout(make_combo_col("FPS", &fps_cb), 1);
    opts_row->addLayout(make_combo_col("Bitrate", &br_cb), 1);
    layout->addLayout(opts_row);

    res_cb->addItem("720p (1280x720)", QSize(1280, 720));
    res_cb->addItem("1080p (1920x1080)", QSize(1920, 1080));
    res_cb->addItem("480p (854x480)", QSize(854, 480));
    res_cb->setCurrentIndex(0);

    fps_cb->addItem("15 FPS", 15);
    fps_cb->addItem("30 FPS", 30);
    fps_cb->addItem("60 FPS", 60);
    fps_cb->setCurrentIndex(1);

    br_cb->addItem("1000 kbps", 1000);
    br_cb->addItem("2000 kbps", 2000);
    br_cb->addItem("3500 kbps", 3500);
    br_cb->addItem("5000 kbps", 5000);
    br_cb->addItem("7500 kbps", 7500);
    br_cb->addItem("10000 kbps", 10000);
    {
        QReadLocker lk(&config.lock);
        int br_idx = br_cb->findData(config.stream_target_bitrate);
        br_cb->setCurrentIndex(br_idx >= 0 ? br_idx : 3);
    }

    QCheckBox *audio_cb = new QCheckBox("Share Audio (App / System)");
    audio_cb->setChecked(true);
    audio_cb->setCursor(Qt::PointingHandCursor);
    layout->addWidget(audio_cb);

    // Action buttons
    QHBoxLayout *btn_row = new QHBoxLayout();
    btn_row->setSpacing(8);
    QPushButton *cancel_btn = new QPushButton("Cancel");
    cancel_btn->setObjectName("popup_close_btn");
    cancel_btn->setCursor(Qt::PointingHandCursor);
    cancel_btn->setFixedHeight(34);

    QPushButton *start_btn = new QPushButton("Go Live");
    start_btn->setObjectName("popup_primary_btn");
    start_btn->setCursor(Qt::PointingHandCursor);
    start_btn->setFixedHeight(34);

    btn_row->addWidget(cancel_btn, 1);
    btn_row->addWidget(start_btn, 1);
    layout->addLayout(btn_row);

    QPopup *popup = new QPopup(parent, 22, 22);
    popup->set_panel_width(440, 500);
    popup->panel->setLayout(layout);

    auto sources_store = std::make_shared<QList<stream_source_item_t>>();
    auto current_tab = std::make_shared<uint8_t>(STREAM_SOURCE_SCREEN);

    auto style_tabs = [tab_screen, tab_window, tab_camera, current_tab]() {
        QString active_ss = QString(
            "QPushButton { background: %1; color: %2; border: none; border-radius: 5px; font-weight: 600; }"
        ).arg(global_theme.primary, global_theme.primary_foreground);
        QString idle_ss = QString(
            "QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 5px; }"
            "QPushButton:hover { background: %4; }"
        ).arg(global_theme.secondary, global_theme.foreground, global_theme.border, global_theme.accent);

        tab_screen->setStyleSheet(*current_tab == STREAM_SOURCE_SCREEN ? active_ss : idle_ss);
        tab_window->setStyleSheet(*current_tab == STREAM_SOURCE_WINDOW ? active_ss : idle_ss);
        tab_camera->setStyleSheet(*current_tab == STREAM_SOURCE_CAMERA ? active_ss : idle_ss);
    };

    auto populate_list = [source_list, sources_store, current_tab, start_btn, audio_cb]() {
        audio_cb->setVisible(*current_tab != STREAM_SOURCE_CAMERA);
        source_list->clear();
        sources_store->clear();

        if (*current_tab == STREAM_SOURCE_SCREEN) {
            *sources_store = stream_enumerate_screens();
        } else if (*current_tab == STREAM_SOURCE_WINDOW) {
            *sources_store = stream_enumerate_windows();
        } else {
            *sources_store = stream_enumerate_cameras();
        }

        if (sources_store->isEmpty()) {
            QString empty_msg = (*current_tab == STREAM_SOURCE_CAMERA)
                ? "No camera / webcam detected"
                : (*current_tab == STREAM_SOURCE_WINDOW ? "No open application windows found" : "No screens detected");
            QListWidgetItem *it = new QListWidgetItem(empty_msg);
            it->setFlags(Qt::NoItemFlags);
            source_list->addItem(it);
            start_btn->setEnabled(false);
        } else {
            for (const auto &src : *sources_store) {
                QString label = src.title;
                if (src.source_type == STREAM_SOURCE_WINDOW && src.native_size.isValid()) {
                    label += QString("  (%1x%2)").arg(src.native_size.width()).arg(src.native_size.height());
                }
                source_list->addItem(label);
            }
            source_list->setCurrentRow(0);
            start_btn->setEnabled(true);
        }
    };

    QObject::connect(tab_screen, &QPushButton::clicked, popup, [current_tab, style_tabs, populate_list]() {
        *current_tab = STREAM_SOURCE_SCREEN;
        style_tabs();
        populate_list();
    });
    QObject::connect(tab_window, &QPushButton::clicked, popup, [current_tab, style_tabs, populate_list]() {
        *current_tab = STREAM_SOURCE_WINDOW;
        style_tabs();
        populate_list();
    });
    QObject::connect(tab_camera, &QPushButton::clicked, popup, [current_tab, style_tabs, populate_list]() {
        *current_tab = STREAM_SOURCE_CAMERA;
        style_tabs();
        populate_list();
    });
    QObject::connect(refresh_btn, &QPushButton::clicked, popup, [populate_list]() {
        populate_list();
    });

    QObject::connect(cancel_btn, &QPushButton::clicked, popup, [popup]() {
        popup->deleteLater();
    });

    QObject::connect(start_btn, &QPushButton::clicked, popup, [popup, source_list, sources_store, res_cb, fps_cb, br_cb, audio_cb]() {
        int row = source_list->currentRow();
        if (row < 0 || row >= sources_store->size()) return;

        const stream_source_item_t &src = (*sources_store)[row];
        QSize res = res_cb->currentData().toSize();
        stream_start_config_t cfg;
        cfg.source_type = src.source_type;
        cfg.screen_index = src.screen_index;
        cfg.screen_phys_rect = src.screen_phys_rect;
        cfg.window_handle = src.window_handle;
        cfg.camera_id = src.camera_id;
        cfg.title = src.title;
        cfg.target_width = res.width();
        cfg.target_height = res.height();
        cfg.fps = fps_cb->currentData().toInt();
        cfg.bitrate_kbps = br_cb->currentData().toInt();
        cfg.share_audio = (src.source_type != STREAM_SOURCE_CAMERA) && audio_cb->isChecked();

        if (stream_start_local(cfg)) {
            popup->deleteLater();
        }
    });

    style_tabs();
    populate_list();
    popup->raise();
    popup->show();
    return popup;
}

#endif // STREAM_PICKER_POPUP_H
