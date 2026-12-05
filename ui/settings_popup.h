#ifndef SETTINGS_POPUP_H
#define SETTINGS_POPUP_H

#include <QComboBox>
#include <QButtonGroup>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QFrame>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDesktopServices>
#include <QUrl>
#include <QProgressBar>
#include <QFile>
#include <QDir>
#include <QProcess>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif
#include "common/version.h"
#include "functions/voice.h"
#include "functions/sound.h"
#include "ui/popup.h"
#include "utils/theme.h"

inline QScrollArea* make_settings_scroll_page(QWidget *content_widget) {
    QScrollArea *scroll = new QScrollArea();
    scroll->setObjectName("settings_page_scroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    if (content_widget) {
        content_widget->setObjectName("settings_page_content");
    }
    scroll->setWidget(content_widget);
    return scroll;
}

inline QWidget* create_general_settings_page() {
    QWidget *page = new QWidget();
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    QLabel *title = new QLabel("General");
    title->setObjectName("popup_section_title");
    layout->addWidget(title);

    QLabel *theme_label = new QLabel("Theme (Appearance)");
    theme_label->setObjectName("popup_muted_lbl");
    layout->addWidget(theme_label);

    QComboBox *theme_combo = new QComboBox();
    theme_combo->setFixedHeight(32);
    style_combobox(theme_combo);

    QStringList themes = get_available_themes();
    for (const QString &t : themes) {
        theme_combo->addItem(t, t);
    }
    int cur_idx = theme_combo->findData(theme_path);
    if (cur_idx >= 0) theme_combo->setCurrentIndex(cur_idx);

    QObject::connect(theme_combo, qOverload<int>(&QComboBox::currentIndexChanged), [theme_combo](int index) {
        QString sel_theme = theme_combo->itemData(index).toString();
        if (!sel_theme.isEmpty() && on_theme_changed) {
            on_theme_changed(sel_theme);
        }
    });
    layout->addWidget(theme_combo);

    layout->addSpacing(14);
    QLabel *conn_title = new QLabel("Connection");
    conn_title->setObjectName("popup_section_title");
    layout->addWidget(conn_title);

    QLabel *port_label = new QLabel("Default Server Port (used when no :port is specified)");
    port_label->setObjectName("popup_muted_lbl");
    layout->addWidget(port_label);

    QSpinBox *port_spin = new QSpinBox();
    port_spin->setRange(1, 65535);
    port_spin->setFixedHeight(32);
    {
        QReadLocker lk(&config.lock);
        port_spin->setValue(qBound(1, config.default_port, 65535));
    }
    QObject::connect(port_spin, qOverload<int>(&QSpinBox::valueChanged), [](int val) {
        {
            QWriteLocker lk(&config.lock);
            config.default_port = qBound(1, val, 65535);
        }
        write_config_async();
    });
    layout->addWidget(port_spin);

    layout->addSpacing(14);
    QLabel *storage_title = new QLabel("Storage & Cache");
    storage_title->setObjectName("popup_section_title");
    layout->addWidget(storage_title);

    QLabel *cache_desc = new QLabel("Temporary preview images stored in %temp% can be cleared:");
    cache_desc->setObjectName("popup_muted_lbl");
    layout->addWidget(cache_desc);

    QPushButton *purge_btn = new QPushButton("Purge Temporary Image Cache");
    purge_btn->setObjectName("popup_secondary_btn");
    purge_btn->setCursor(Qt::PointingHandCursor);
    purge_btn->setFixedHeight(30);

    QLabel *purge_status = new QLabel("");
    purge_status->setObjectName("purge_status_lbl");

    QObject::connect(purge_btn, &QPushButton::clicked, [purge_btn, purge_status]() {
        clear_temporary_image_cache();
        purge_status->setText("Temporary preview cache purged successfully!");
    });

    layout->addWidget(purge_btn);
    layout->addWidget(purge_status);

    layout->addStretch(1);
    return page;
}

inline QWidget* create_voice_settings_page() {
    QWidget *page = new QWidget();
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    QLabel *title = new QLabel("Voice Settings");
    title->setObjectName("popup_section_title");
    layout->addWidget(title);

    QLabel *input_label = new QLabel("Input Device (Microphone)");
    input_label->setObjectName("popup_muted_lbl");
    layout->addWidget(input_label);

    QComboBox *input_combo = new QComboBox();
    input_combo->setFixedHeight(32);
    style_combobox(input_combo);
    input_combo->addItem("System default device", QByteArray());
    int selected_index = 0;
    for (const QAudioDevice &device : QMediaDevices::audioInputs()) {
        input_combo->addItem(device.description(), device.id());
        if (!voice_ui_state.input_device_id.isEmpty() && device.id() == voice_ui_state.input_device_id) {
            selected_index = input_combo->count() - 1;
        }
    }
    input_combo->setCurrentIndex(selected_index);
    QObject::connect(input_combo, qOverload<int>(&QComboBox::currentIndexChanged),
                     [input_combo](int index) {
        voice_set_input_device(input_combo->itemData(index).toByteArray());
    });
    layout->addWidget(input_combo);

    layout->addSpacing(8);
    QLabel *mic_vol_label = new QLabel(QString("Microphone Volume: %1%").arg(voice_ui_state.input_volume));
    mic_vol_label->setObjectName("popup_muted_lbl");

    QSlider *mic_vol_slider = new QSlider(Qt::Horizontal);
    mic_vol_slider->setRange(0, 200);
    mic_vol_slider->setValue(voice_ui_state.input_volume);

    QObject::connect(mic_vol_slider, &QSlider::valueChanged, [mic_vol_label](int val) {
        mic_vol_label->setText(QString("Microphone Volume: %1%").arg(val));
        voice_set_input_volume(val, false);
    });
    QObject::connect(mic_vol_slider, &QSlider::sliderReleased, [mic_vol_slider]() {
        voice_set_input_volume(mic_vol_slider->value(), true);
    });

    layout->addWidget(mic_vol_label);
    layout->addWidget(mic_vol_slider);

    QLabel *bitrate_label = new QLabel();
    bitrate_label->setObjectName("popup_muted_lbl");
    auto update_bitrate_label = [bitrate_label](int bitrate_kbps) {
        bitrate_label->setText(QString("Voice bitrate: %1 kbps").arg(bitrate_kbps));
    };

    QSlider *bitrate_slider = new QSlider(Qt::Horizontal);
    bitrate_slider->setRange(16, 128);
    bitrate_slider->setSingleStep(1);
    bitrate_slider->setPageStep(4);
    bitrate_slider->setValue(voice_ui_state.bitrate_kbps);
    update_bitrate_label(bitrate_slider->value());
    QObject::connect(bitrate_slider, &QSlider::valueChanged, bitrate_label, update_bitrate_label);
    QObject::connect(bitrate_slider, &QSlider::valueChanged, [](int bitrate_kbps) {
        voice_set_bitrate(bitrate_kbps, false);
    });
    QObject::connect(bitrate_slider, &QSlider::sliderReleased, [bitrate_slider]() {
        voice_set_bitrate(bitrate_slider->value(), true);
    });

    layout->addSpacing(8);
    layout->addWidget(bitrate_label);
    layout->addWidget(bitrate_slider);

    layout->addSpacing(10);
    QCheckBox *vad_checkbox = new QCheckBox("Enable Voice Activity Detection (VAD)");
    vad_checkbox->setChecked(voice_ui_state.vad_enabled);

    QLabel *vad_label = new QLabel(QString("Voice threshold: %1 dB").arg(voice_ui_state.vad_threshold_db));
    vad_label->setObjectName("popup_muted_lbl");
    vad_label->setEnabled(voice_ui_state.vad_enabled);

    QSlider *vad_slider = new QSlider(Qt::Horizontal);
    vad_slider->setRange(-70, -10);
    vad_slider->setValue(voice_ui_state.vad_threshold_db);
    vad_slider->setEnabled(voice_ui_state.vad_enabled);

    QObject::connect(vad_checkbox, &QCheckBox::toggled, [vad_slider, vad_label](bool checked) {
        vad_slider->setEnabled(checked);
        vad_label->setEnabled(checked);
        voice_set_vad_enabled(checked);
    });

    QObject::connect(vad_slider, &QSlider::valueChanged, [vad_label](int val) {
        vad_label->setText(QString("Voice threshold: %1 dB").arg(val));
        voice_set_vad_threshold(val, false);
    });
    QObject::connect(vad_slider, &QSlider::sliderReleased, [vad_slider]() {
        voice_set_vad_threshold(vad_slider->value(), true);
    });

    layout->addWidget(vad_checkbox);
    layout->addWidget(vad_label);
    layout->addWidget(vad_slider);

    layout->addSpacing(10);
    QCheckBox *ns_checkbox = new QCheckBox("Enable Noise Suppression");
    ns_checkbox->setChecked(voice_ui_state.noise_suppression_enabled);

    QLabel *ns_label = new QLabel(QString("Noise suppression strength: %1%").arg(voice_ui_state.noise_suppression_level));
    ns_label->setObjectName("popup_muted_lbl");
    ns_label->setEnabled(voice_ui_state.noise_suppression_enabled);

    QSlider *ns_slider = new QSlider(Qt::Horizontal);
    ns_slider->setRange(1, 100);
    ns_slider->setValue(voice_ui_state.noise_suppression_level);
    ns_slider->setEnabled(voice_ui_state.noise_suppression_enabled);

    QObject::connect(ns_checkbox, &QCheckBox::toggled, [ns_slider, ns_label](bool checked) {
        ns_slider->setEnabled(checked);
        ns_label->setEnabled(checked);
        voice_set_noise_suppression_enabled(checked);
    });

    QObject::connect(ns_slider, &QSlider::valueChanged, [ns_label](int val) {
        ns_label->setText(QString("Noise suppression strength: %1%").arg(val));
        voice_set_noise_suppression_level(val, false);
    });
    QObject::connect(ns_slider, &QSlider::sliderReleased, [ns_slider]() {
        voice_set_noise_suppression_level(ns_slider->value(), true);
    });

    layout->addWidget(ns_checkbox);
    layout->addWidget(ns_label);
    layout->addWidget(ns_slider);

    layout->addSpacing(10);
    QLabel *test_section = new QLabel("Microphone Test");
    test_section->setObjectName("popup_section_title");
    layout->addWidget(test_section);

    QPushButton *test_btn = new QPushButton("Test Microphone");
    test_btn->setObjectName("popup_secondary_btn");
    test_btn->setCursor(Qt::PointingHandCursor);
    test_btn->setFixedHeight(28);

    QProgressBar *test_bar = new QProgressBar();
    test_bar->setRange(0, 100);
    test_bar->setValue(0);
    test_bar->setTextVisible(false);
    test_bar->setFixedHeight(8);

    QLabel *test_level_lbl = new QLabel("Level: 0% (-100 dB)");
    test_level_lbl->setObjectName("popup_muted_lbl");

    QObject::connect(test_btn, &QPushButton::clicked, [test_btn, test_bar, test_level_lbl]() {
        if (!voice_mic_test_active) {
            test_btn->setText("Stop Testing");
            voice_start_mic_test();
            on_voice_mic_test_level = [test_bar, test_level_lbl](int lvl, double db) {
                if (test_bar) test_bar->setValue(lvl);
                if (test_level_lbl) test_level_lbl->setText(QString("Level: %1% (%2 dB)").arg(lvl).arg((int)db));
            };
        } else {
            test_btn->setText("Test Microphone");
            voice_stop_mic_test();
            on_voice_mic_test_level = nullptr;
            if (test_bar) test_bar->setValue(0);
            if (test_level_lbl) test_level_lbl->setText("Level: 0% (-100 dB)");
        }
    });

    layout->addWidget(test_btn);
    layout->addWidget(test_bar);
    layout->addWidget(test_level_lbl);
    layout->addStretch(1);
    return page;
}

inline QWidget* create_audio_settings_page() {
    QWidget *page = new QWidget();
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    QLabel *title = new QLabel("Audio Settings");
    title->setObjectName("popup_section_title");
    layout->addWidget(title);

    QLabel *label = new QLabel("Output Device (Playback)");
    label->setObjectName("popup_muted_lbl");
    layout->addWidget(label);

    QComboBox *device_combo = new QComboBox();
    device_combo->setFixedHeight(32);
    style_combobox(device_combo);
    device_combo->addItem("System default device", QByteArray());

    int selected_index = 0;
    for (const QAudioDevice &device : QMediaDevices::audioOutputs()) {
        device_combo->addItem(device.description(), device.id());
        if (!voice_ui_state.output_device_id.isEmpty() && device.id() == voice_ui_state.output_device_id) {
            selected_index = device_combo->count() - 1;
        }
    }

    device_combo->setCurrentIndex(selected_index);
    QObject::connect(device_combo, qOverload<int>(&QComboBox::currentIndexChanged),
                     [device_combo](int index) {
        voice_set_output_device(device_combo->itemData(index).toByteArray());
    });

    layout->addWidget(device_combo);

    layout->addSpacing(10);
    QLabel *vol_label = new QLabel(QString("Playback Volume: %1%").arg(voice_ui_state.output_volume));
    vol_label->setObjectName("popup_muted_lbl");

    QSlider *vol_slider = new QSlider(Qt::Horizontal);
    vol_slider->setRange(0, 150);
    vol_slider->setValue(voice_ui_state.output_volume);

    QObject::connect(vol_slider, &QSlider::valueChanged, [vol_label](int val) {
        vol_label->setText(QString("Playback Volume: %1%").arg(val));
        voice_set_output_volume(val, false);
    });
    QObject::connect(vol_slider, &QSlider::sliderReleased, [vol_slider]() {
        voice_set_output_volume(vol_slider->value(), true);
    });

    layout->addWidget(vol_label);
    layout->addWidget(vol_slider);

    layout->addSpacing(12);
    QLabel *sfx_title = new QLabel("Sound Effects");
    sfx_title->setObjectName("popup_section_title");
    layout->addWidget(sfx_title);

    QCheckBox *sfx_cb = new QCheckBox("Enable Sound Effects");
    sfx_cb->setChecked(config.sfx_enabled);
    layout->addWidget(sfx_cb);

    QLabel *sfx_vol_label = new QLabel(QString("Sound Effects Volume: %1%").arg(config.sfx_volume));
    sfx_vol_label->setObjectName("popup_muted_lbl");
    sfx_vol_label->setEnabled(config.sfx_enabled);

    QSlider *sfx_vol_slider = new QSlider(Qt::Horizontal);
    sfx_vol_slider->setRange(0, 100);
    sfx_vol_slider->setValue(config.sfx_volume);
    sfx_vol_slider->setEnabled(config.sfx_enabled);

    QObject::connect(sfx_cb, &QCheckBox::toggled, [sfx_vol_slider, sfx_vol_label](bool checked) {
        sfx_vol_slider->setEnabled(checked);
        sfx_vol_label->setEnabled(checked);
        {
            QWriteLocker lock(&config.lock);
            config.sfx_enabled = checked;
        }
        write_config_async();
    });

    QObject::connect(sfx_vol_slider, &QSlider::valueChanged, [sfx_vol_label](int val) {
        sfx_vol_label->setText(QString("Sound Effects Volume: %1%").arg(val));
        sound_update_volume(val);
        {
            QWriteLocker lock(&config.lock);
            config.sfx_volume = val;
        }
    });

    QObject::connect(sfx_vol_slider, &QSlider::sliderReleased, []() {
        write_config_async();
    });

    layout->addWidget(sfx_vol_label);
    layout->addWidget(sfx_vol_slider);

    layout->addStretch(1);
    return page;
}

inline QWidget* create_stream_settings_page() {
    QWidget *page = new QWidget();
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    QLabel *title = new QLabel("Encoder Settings (OBS Style)");
    title->setObjectName("popup_section_title");
    layout->addWidget(title);

    QLabel *hint = new QLabel("Auto selects your GPU encoder (AMD AMF / NVIDIA NVENC / Intel QSV) if available, with CPU x264 fallback.");
    hint->setObjectName("popup_muted_lbl");
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto make_row_label = [layout](const QString &text) {
        QLabel *lbl = new QLabel(text);
        lbl->setObjectName("popup_muted_lbl");
        layout->addWidget(lbl);
    };

    // 1. Video Encoder
    make_row_label("Video Encoder");
    QComboBox *enc_cb = new QComboBox();
    enc_cb->setFixedHeight(32);
    style_combobox(enc_cb);
    enc_cb->addItem("Auto (GPU -> CPU Fallback)", "auto");
    enc_cb->addItem("H264/AVC (AMD AMF - h264_amf)", "h264_amf");
    enc_cb->addItem("H264/AVC (NVIDIA NVENC - h264_nvenc)", "h264_nvenc");
    enc_cb->addItem("H264/AVC (Intel QSV - h264_qsv)", "h264_qsv");
    enc_cb->addItem("Software x264 (libx264)", "libx264");
    enc_cb->addItem("MPEG4 (Lightweight)", "mpeg4");
    layout->addWidget(enc_cb);

    // 2. Rate Control & Quality Preset
    QHBoxLayout *rq_row = new QHBoxLayout();
    rq_row->setSpacing(8);

    QVBoxLayout *rc_col = new QVBoxLayout();
    rc_col->setSpacing(3);
    QLabel *rc_lbl = new QLabel("Rate Control Method");
    rc_lbl->setObjectName("popup_muted_lbl");
    QComboBox *rc_cb = new QComboBox();
    rc_cb->setFixedHeight(30);
    style_combobox(rc_cb);
    rc_cb->addItem("Constant Bitrate (CBR)", "cbr");
    rc_cb->addItem("Variable Bitrate (VBR)", "vbr");
    rc_cb->addItem("Constant QP (CQP)", "cqp");
    rc_col->addWidget(rc_lbl);
    rc_col->addWidget(rc_cb);

    QVBoxLayout *qual_col = new QVBoxLayout();
    qual_col->setSpacing(3);
    QLabel *qual_lbl = new QLabel("Quality Preset");
    qual_lbl->setObjectName("popup_muted_lbl");
    QComboBox *qual_cb = new QComboBox();
    qual_cb->setFixedHeight(30);
    style_combobox(qual_cb);
    qual_cb->addItem("Speed (Lowest Latency)", "speed");
    qual_cb->addItem("Balanced", "balanced");
    qual_cb->addItem("Quality", "quality");
    qual_col->addWidget(qual_lbl);
    qual_col->addWidget(qual_cb);

    rq_row->addLayout(rc_col, 1);
    rq_row->addLayout(qual_col, 1);
    layout->addLayout(rq_row);

    // 3. Target Bitrate, Keyframe Interval, Profile
    QHBoxLayout *bkp_row = new QHBoxLayout();
    bkp_row->setSpacing(8);

    QVBoxLayout *br_col = new QVBoxLayout();
    br_col->setSpacing(3);
    QLabel *br_lbl = new QLabel("Target Bitrate (kbps)");
    br_lbl->setObjectName("popup_muted_lbl");
    QComboBox *br_cb = new QComboBox();
    br_cb->setFixedHeight(30);
    style_combobox(br_cb);
    br_cb->addItem("1000", 1000);
    br_cb->addItem("2000", 2000);
    br_cb->addItem("3500", 3500);
    br_cb->addItem("5000", 5000);
    br_cb->addItem("7500", 7500);
    br_cb->addItem("10000", 10000);
    br_col->addWidget(br_lbl);
    br_col->addWidget(br_cb);

    QVBoxLayout *gop_col = new QVBoxLayout();
    gop_col->setSpacing(3);
    QLabel *gop_lbl = new QLabel("Keyframe Interval");
    gop_lbl->setObjectName("popup_muted_lbl");
    QComboBox *gop_cb = new QComboBox();
    gop_cb->setFixedHeight(30);
    style_combobox(gop_cb);
    gop_cb->addItem("1.000 s", 1);
    gop_cb->addItem("2.000 s", 2);
    gop_cb->addItem("3.000 s", 3);
    gop_cb->addItem("5.000 s", 5);
    gop_col->addWidget(gop_lbl);
    gop_col->addWidget(gop_cb);

    QVBoxLayout *prof_col = new QVBoxLayout();
    prof_col->setSpacing(3);
    QLabel *prof_lbl = new QLabel("Profile");
    prof_lbl->setObjectName("popup_muted_lbl");
    QComboBox *prof_cb = new QComboBox();
    prof_cb->setFixedHeight(30);
    style_combobox(prof_cb);
    prof_cb->addItem("baseline", "baseline");
    prof_cb->addItem("main", "main");
    prof_cb->addItem("high", "high");
    prof_col->addWidget(prof_lbl);
    prof_col->addWidget(prof_cb);

    bkp_row->addLayout(br_col, 1);
    bkp_row->addLayout(gop_col, 1);
    bkp_row->addLayout(prof_col, 1);
    layout->addLayout(bkp_row);

    // 4. Filler Data (CBR)
    QCheckBox *filler_cb = new QCheckBox("Filler Data (Strict CBR padding)");
    filler_cb->setCursor(Qt::PointingHandCursor);
    layout->addWidget(filler_cb);

    // 5. CQP slider (used when Rate Control == CQP)
    QHBoxLayout *qp_hdr = new QHBoxLayout();
    QLabel *qp_lbl = new QLabel("CQP Level (14 = High Quality, 28 = Lightweight)");
    qp_lbl->setObjectName("popup_muted_lbl");
    QLabel *qp_val_lbl = new QLabel("18");
    qp_val_lbl->setObjectName("popup_muted_lbl");
    qp_hdr->addWidget(qp_lbl, 1);
    qp_hdr->addWidget(qp_val_lbl, 0);
    layout->addLayout(qp_hdr);

    QSlider *qp_slider = new QSlider(Qt::Horizontal);
    qp_slider->setRange(10, 35);
    layout->addWidget(qp_slider);

    // 6. Capture Method & Scale Filter
    QHBoxLayout *cs_row = new QHBoxLayout();
    cs_row->setSpacing(8);

    QVBoxLayout *cap_col = new QVBoxLayout();
    cap_col->setSpacing(3);
    QLabel *cap_lbl = new QLabel("Capture Method");
    cap_lbl->setObjectName("popup_muted_lbl");
    QComboBox *cap_cb = new QComboBox();
    cap_cb->setFixedHeight(30);
    style_combobox(cap_cb);
    cap_cb->addItem("Auto (DXGI -> GDI)", "auto");
    cap_cb->addItem("DXGI (60 FPS GPU)", "dxgi");
    cap_cb->addItem("GDI (Legacy)", "gdi");
    cap_col->addWidget(cap_lbl);
    cap_col->addWidget(cap_cb);

    QVBoxLayout *scale_col = new QVBoxLayout();
    scale_col->setSpacing(3);
    QLabel *scale_lbl = new QLabel("Scale Filter (swscale)");
    scale_lbl->setObjectName("popup_muted_lbl");
    QComboBox *scale_cb = new QComboBox();
    scale_cb->setFixedHeight(30);
    style_combobox(scale_cb);
    scale_cb->addItem("Point (Fastest)", "point");
    scale_cb->addItem("Fast Bilinear", "fast_bilinear");
    scale_cb->addItem("Bilinear (Sharper)", "bilinear");
    scale_col->addWidget(scale_lbl);
    scale_col->addWidget(scale_cb);

    cs_row->addLayout(cap_col, 1);
    cs_row->addLayout(scale_col, 1);
    layout->addLayout(cs_row);

    // 7. Extra x264-params (optional)
    make_row_label("Extra x264 Options (Optional)");
    QLineEdit *extra_edit = new QLineEdit();
    extra_edit->setPlaceholderText("key=val:key2=val2");
    extra_edit->setFixedHeight(30);
    layout->addWidget(extra_edit);

    // 8. Reset Defaults
    QPushButton *reset_btn = new QPushButton("Reset Stream Defaults (OBS CBR)");
    reset_btn->setObjectName("popup_secondary_btn");
    reset_btn->setCursor(Qt::PointingHandCursor);
    reset_btn->setFixedHeight(30);
    layout->addWidget(reset_btn);

    auto load_from_config = [=]() {
        QReadLocker lk(&config.lock);
        int i = enc_cb->findData(config.stream_encoder);
        enc_cb->setCurrentIndex(i >= 0 ? i : 0);
        i = rc_cb->findData(config.stream_rate_control);
        rc_cb->setCurrentIndex(i >= 0 ? i : 0);
        i = qual_cb->findData(config.stream_quality_preset);
        qual_cb->setCurrentIndex(i >= 0 ? i : 1);
        i = br_cb->findData(config.stream_target_bitrate);
        br_cb->setCurrentIndex(i >= 0 ? i : 3);
        i = gop_cb->findData(config.stream_gop_seconds);
        gop_cb->setCurrentIndex(i >= 0 ? i : 1);
        i = prof_cb->findData(config.stream_profile);
        prof_cb->setCurrentIndex(i >= 0 ? i : 1);
        filler_cb->setChecked(config.stream_filler_data);
        qp_slider->setValue(qBound(10, config.stream_qpmin, 35));
        qp_val_lbl->setText(QString::number(qp_slider->value()));
        i = cap_cb->findData(config.stream_capture_mode);
        cap_cb->setCurrentIndex(i >= 0 ? i : 0);
        i = scale_cb->findData(config.stream_scale_filter);
        scale_cb->setCurrentIndex(i >= 0 ? i : 1);
        extra_edit->setText(config.stream_extra_x264_params);
    };

    load_from_config();

    QObject::connect(enc_cb, qOverload<int>(&QComboBox::currentIndexChanged), [enc_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_encoder = enc_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(rc_cb, qOverload<int>(&QComboBox::currentIndexChanged), [rc_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_rate_control = rc_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(qual_cb, qOverload<int>(&QComboBox::currentIndexChanged), [qual_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_quality_preset = qual_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(br_cb, qOverload<int>(&QComboBox::currentIndexChanged), [br_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_target_bitrate = br_cb->currentData().toInt(); }
        write_config_async();
    });
    QObject::connect(gop_cb, qOverload<int>(&QComboBox::currentIndexChanged), [gop_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_gop_seconds = gop_cb->currentData().toInt(); }
        write_config_async();
    });
    QObject::connect(prof_cb, qOverload<int>(&QComboBox::currentIndexChanged), [prof_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_profile = prof_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(filler_cb, &QCheckBox::toggled, [](bool checked) {
        { QWriteLocker lk(&config.lock); config.stream_filler_data = checked; }
        write_config_async();
    });
    QObject::connect(qp_slider, &QSlider::valueChanged, [qp_val_lbl](int val) {
        qp_val_lbl->setText(QString::number(val));
        { QWriteLocker lk(&config.lock); config.stream_qpmin = val; }
        write_config_async();
    });
    QObject::connect(cap_cb, qOverload<int>(&QComboBox::currentIndexChanged), [cap_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_capture_mode = cap_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(scale_cb, qOverload<int>(&QComboBox::currentIndexChanged), [scale_cb](int) {
        { QWriteLocker lk(&config.lock); config.stream_scale_filter = scale_cb->currentData().toString(); }
        write_config_async();
    });
    QObject::connect(extra_edit, &QLineEdit::editingFinished, [extra_edit]() {
        { QWriteLocker lk(&config.lock); config.stream_extra_x264_params = extra_edit->text().trimmed(); }
        write_config_async();
    });
    QObject::connect(reset_btn, &QPushButton::clicked, [load_from_config]() {
        {
            QWriteLocker lk(&config.lock);
            config.stream_encoder = "auto";
            config.stream_rate_control = "cbr";
            config.stream_quality_preset = "balanced";
            config.stream_target_bitrate = 5000;
            config.stream_gop_seconds = 2;
            config.stream_profile = "main";
            config.stream_filler_data = false;
            config.stream_qpmin = 18;
            config.stream_threads = 4;
            config.stream_capture_mode = "auto";
            config.stream_scale_filter = "fast_bilinear";
            config.stream_extra_x264_params.clear();
        }
        write_config_async();
        load_from_config();
    });

    layout->addStretch(1);
    return page;
}

inline QWidget* create_about_settings_page() {
    QWidget *page = new QWidget();
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    QLabel *title = new QLabel("About Echo");
    title->setObjectName("popup_section_title");
    layout->addWidget(title);

    QLabel *version_lbl = new QLabel(QString("Version: %1").arg(ECHO_VERSION));
    version_lbl->setObjectName("popup_muted_lbl");
    layout->addWidget(version_lbl);

    QLabel *qt_ver_lbl = new QLabel(QString("Qt Version: %1").arg(QString::fromLatin1(qVersion())));
    qt_ver_lbl->setObjectName("popup_muted_lbl");
    layout->addWidget(qt_ver_lbl);

    QLabel *desc_lbl = new QLabel("Private, server-authoritative voice call & chat application.");
    desc_lbl->setObjectName("popup_muted_lbl");
    desc_lbl->setWordWrap(true);
    layout->addWidget(desc_lbl);

    layout->addSpacing(10);
    QLabel *repo_title = new QLabel("Repository");
    repo_title->setObjectName("popup_section_title");
    layout->addWidget(repo_title);

    QLabel *repo_lbl = new QLabel("<a href=\"https://github.com/yurixahri/echo\" style=\"color: " + global_theme.primary + "; text-decoration: underline;\">https://github.com/yurixahri/echo</a>");
    repo_lbl->setOpenExternalLinks(true);
    layout->addWidget(repo_lbl);

    layout->addSpacing(10);
    QLabel *update_title = new QLabel("Updates");
    update_title->setObjectName("popup_section_title");
    layout->addWidget(update_title);

    QPushButton *check_update_btn = new QPushButton("Check for Updates");
    check_update_btn->setObjectName("popup_secondary_btn");
    check_update_btn->setCursor(Qt::PointingHandCursor);
    check_update_btn->setFixedHeight(30);

    QLabel *update_status = new QLabel("");
    update_status->setObjectName("popup_muted_lbl");
    update_status->setWordWrap(true);

    QProgressBar *update_progress = new QProgressBar();
    update_progress->setRange(0, 100);
    update_progress->setValue(0);
    update_progress->setFixedHeight(14);
    update_progress->setTextVisible(true);
    update_progress->hide();

    QPushButton *action_btn = new QPushButton("Install Update");
    action_btn->setObjectName("popup_primary_btn");
    action_btn->setCursor(Qt::PointingHandCursor);
    action_btn->setFixedHeight(30);
    action_btn->hide();

    QObject::connect(check_update_btn, &QPushButton::clicked, [page, check_update_btn, update_status, update_progress, action_btn]() {
        check_update_btn->setEnabled(false);
        check_update_btn->setText("Checking...");
        update_status->setText("Connecting to GitHub...");
        update_progress->hide();
        action_btn->hide();

        QNetworkAccessManager *nam = new QNetworkAccessManager(page);
        QNetworkRequest req{QUrl("https://api.github.com/repos/yurixahri/echo/releases/latest")};
        req.setHeader(QNetworkRequest::UserAgentHeader, "Echo-Client");
        req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);


        QNetworkReply *reply = nam->get(req);
        QPointer<QPushButton> btn_ptr(check_update_btn);
        QPointer<QLabel> status_ptr(update_status);
        QPointer<QPushButton> act_ptr(action_btn);
        QObject::connect(reply, &QNetworkReply::finished, page, [btn_ptr, status_ptr, act_ptr, reply, nam]() {
            if (!btn_ptr || !status_ptr || !act_ptr) {
                reply->deleteLater();
                nam->deleteLater();
                return;
            }
            btn_ptr->setEnabled(true);
            btn_ptr->setText("Check for Updates");

            if (reply->error() != QNetworkReply::NoError) {
                status_ptr->setText("No releases found or network error. You can visit releases directly:");
                act_ptr->setText("Open GitHub Releases");
                act_ptr->show();
                act_ptr->disconnect(SIGNAL(clicked()));
                QObject::connect(act_ptr, &QPushButton::clicked, []() {
                    QDesktopServices::openUrl(QUrl("https://github.com/yurixahri/echo/releases"));
                });
            } else {
                QByteArray data = reply->readAll();
                QJsonDocument doc = QJsonDocument::fromJson(data);
                QJsonObject obj = doc.object();
                QString tag = obj.value("tag_name").toString().trimmed();
                QString html_url = obj.value("html_url").toString();
                if (html_url.isEmpty()) html_url = "https://github.com/yurixahri/echo/releases";

                auto parse_ver = [](const QString &s) -> QList<int> {
                    QString clean = s.startsWith('v', Qt::CaseInsensitive) ? s.mid(1) : s;
                    QStringList parts = clean.split('.');
                    QList<int> nums;
                    for (const QString &p : parts) nums.append(p.toInt());
                    while (nums.size() < 3) nums.append(0);
                    return nums;
                };

                QList<int> remote_v = parse_ver(tag);
                QList<int> local_v = parse_ver(ECHO_VERSION);
                bool is_newer = (remote_v > local_v);

                if (!tag.isEmpty() && is_newer) {
                    status_ptr->setText("New version available: " + tag);
                    status_ptr->setStyleSheet("color: " + global_theme.primary + "; font-size: 11px;");

                    act_ptr->setText("Download " + tag);
                    act_ptr->show();
                    act_ptr->disconnect(SIGNAL(clicked()));

                    QObject::connect(act_ptr, &QPushButton::clicked, []() {
                        QDesktopServices::openUrl(QUrl("https://github.com/yurixahri/echo/releases"));
                    });
                } else {
                    status_ptr->setText(QString("You are using the latest version (%1).").arg(ECHO_VERSION));
                    status_ptr->setStyleSheet("color: " + global_theme.muted_foreground + "; font-size: 11px;");
                    act_ptr->hide();
                }
            }
            reply->deleteLater();
            nam->deleteLater();
        });
    });

    layout->addWidget(check_update_btn);
    layout->addWidget(update_status);
    layout->addWidget(update_progress);
    layout->addWidget(action_btn);

    layout->addStretch(1);
    return page;
}

inline QPopup* open_settings_popup(QWidget *parent, int gap_x = 20, int gap_y = 25) {
    if (!parent) return nullptr;

    QVBoxLayout *layout = new QVBoxLayout();
    layout->setSpacing(12);
    layout->setContentsMargins(15, 15, 15, 15);

    QLabel *title_label = new QLabel("Settings");
    title_label->setObjectName("popup_title");
    title_label->setAlignment(Qt::AlignCenter);
    layout->addWidget(title_label);

    QWidget *content = new QWidget();
    QHBoxLayout *content_layout = new QHBoxLayout(content);
    content_layout->setContentsMargins(0, 0, 0, 0);
    content_layout->setSpacing(10);

    QStackedWidget *pages = new QStackedWidget();
    pages->setMinimumHeight(240);
    pages->addWidget(make_settings_scroll_page(create_general_settings_page()));
    pages->addWidget(make_settings_scroll_page(create_voice_settings_page()));
    pages->addWidget(make_settings_scroll_page(create_audio_settings_page()));
    pages->addWidget(make_settings_scroll_page(create_stream_settings_page()));
    pages->addWidget(make_settings_scroll_page(create_about_settings_page()));

    QVBoxLayout *navigation_layout = new QVBoxLayout();
    navigation_layout->setSpacing(6);
    navigation_layout->setContentsMargins(0, 0, 0, 0);
    QButtonGroup *section_group = new QButtonGroup(content);
    section_group->setExclusive(true);

    const QStringList section_names = {"General", "Voice", "Audio", "Stream", "About"};
    for (int i = 0; i < section_names.size(); ++i) {
        QPushButton *section_button = new QPushButton(section_names[i]);
        section_button->setObjectName("settings_nav_btn");
        section_button->setCheckable(true);
        section_button->setFixedWidth(90);
        section_button->setFixedHeight(32);
        section_button->setCursor(Qt::PointingHandCursor);
        section_group->addButton(section_button, i);
        navigation_layout->addWidget(section_button);
        QObject::connect(section_button, &QPushButton::clicked, pages, [pages, i]() {
            pages->setCurrentIndex(i);
        });
        if (i == 0) section_button->setChecked(true);
    }
    navigation_layout->addStretch(1);

    QFrame *v_sep = new QFrame();
    v_sep->setObjectName("settings_vsep");
    v_sep->setFrameShape(QFrame::VLine);

    // Navigation on left, content pages on right
    content_layout->addLayout(navigation_layout);
    content_layout->addWidget(v_sep);
    content_layout->addWidget(pages, 1);
    layout->addWidget(content);

    QPushButton *close_button = new QPushButton("Close");
    close_button->setObjectName("popup_close_btn");
    close_button->setCursor(Qt::PointingHandCursor);
    close_button->setFixedHeight(30);
    layout->addWidget(close_button);

    QPopup *popup = new QPopup(parent, gap_x, gap_y);
    popup->set_panel_width(460, 600);
    popup->panel->setLayout(layout);
    popup->setStyleSheet(get_roles_popup_qss(theme_path));
    QObject::connect(close_button, &QPushButton::clicked, popup, &QObject::deleteLater);
    QObject::connect(popup, &QObject::destroyed, []() {
        voice_stop_mic_test();
        on_voice_mic_test_level = nullptr;
    });

    popup->raise();
    popup->show();
    return popup;
}

#endif // SETTINGS_POPUP_H
