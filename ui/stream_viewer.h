#ifndef STREAM_VIEWER_H
#define STREAM_VIEWER_H

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QPainter>
#include <QTimer>
#include <QCloseEvent>
#include <QMouseEvent>
#include <QWindow>
#include <QApplication>
#include <QCursor>
#include <QPointer>
#include "common/types.h"
#include "functions/stream.h"
#include "utils/theme.h"

class StreamVideoCanvas : public QWidget {
public:
    explicit StreamVideoCanvas(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMinimumSize(400, 225);
    }

    void set_frame(const QImage &img) {
        current_frame = img;
        update();
    }

    void clear_frame() {
        current_frame = QImage();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#0d0e12"));

        if (current_frame.isNull()) {
            p.setPen(QColor("#9aa0a6"));
            QFont f = font();
            f.setPointSize(11);
            p.setFont(f);
            p.drawText(rect(), Qt::AlignCenter, "Waiting for stream video...");
            return;
        }

        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        QSize target_sz = current_frame.size().scaled(size(), Qt::KeepAspectRatio);
        QRect dst(
            (width() - target_sz.width()) / 2,
            (height() - target_sz.height()) / 2,
            target_sz.width(),
            target_sz.height());
        p.drawImage(dst, current_frame);
    }

private:
    QImage current_frame;
};

class StreamViewerWindow : public QWidget {
public:
    uint64_t streamer_id = 0;
    QString streamer_name;
    QVBoxLayout *root_layout = nullptr;
    QWidget *title_bar = nullptr;
    QPushButton *min_btn = nullptr;
    QPushButton *max_btn = nullptr;
    QPushButton *win_close_btn = nullptr;
    QLabel *title_lbl = nullptr;

    QWidget *body_panel = nullptr;
    StreamVideoCanvas *canvas = nullptr;

    QWidget *info_bar = nullptr;
    QLabel *source_lbl = nullptr;
    QLabel *res_fps_lbl = nullptr;
    QLabel *fps_lbl = nullptr;
    QLabel *bitrate_lbl = nullptr;
    QLabel *viewers_lbl = nullptr;
    QPushButton *audio_mute_btn = nullptr;
    QSlider *audio_vol_slider = nullptr;
    bool audio_muted = false;
    QPushButton *fs_btn = nullptr;
    QPushButton *stop_btn = nullptr;
    QTimer *poll_timer = nullptr;

    stream_info_t last_info;
    stream_local_stats_t last_local_stats;

    explicit StreamViewerWindow(QWidget *parent = nullptr)
        : QWidget(parent, Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinimizeButtonHint) {
        setObjectName("stream_viewer_window");
        setAttribute(Qt::WA_StyledBackground, true);
        setWindowTitle("Echo Stream");
        setMouseTracking(true);
        setMinimumSize(460, 320);
        resize(960, 600);

        root_layout = new QVBoxLayout(this);
        root_layout->setContentsMargins(2, 2, 2, 2); // Reveal 2px outer border cleanly
        root_layout->setSpacing(0);

        // Custom frameless title bar matching MainWindow (no LIVE badge)
        title_bar = new QWidget(this);
        title_bar->setObjectName("stream_title_bar");
        title_bar->setMouseTracking(true);
        QHBoxLayout *tb_lay = new QHBoxLayout(title_bar);
        tb_lay->setContentsMargins(10, 0, 0, 0);
        tb_lay->setSpacing(6);

        title_lbl = new QLabel("Echo Stream", title_bar);
        title_lbl->setObjectName("stream_title_lbl");
        title_lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tb_lay->addWidget(title_lbl, 1);

#ifdef Q_OS_WIN
        min_btn = new QPushButton(QString::fromUtf16(u"\uE921"), title_bar);
        max_btn = new QPushButton(QString::fromUtf16(u"\uE922"), title_bar);
        win_close_btn = new QPushButton(QString::fromUtf16(u"\uE8BB"), title_bar);
#else
        min_btn = new QPushButton("─", title_bar);
        max_btn = new QPushButton("□", title_bar);
        win_close_btn = new QPushButton("✕", title_bar);
#endif
        min_btn->setFocusPolicy(Qt::NoFocus);
        max_btn->setFocusPolicy(Qt::NoFocus);
        win_close_btn->setFocusPolicy(Qt::NoFocus);
        win_close_btn->setObjectName("close");

        connect(min_btn, &QPushButton::clicked, this, &QWidget::showMinimized);
        connect(max_btn, &QPushButton::clicked, this, [this]() {
            if (isMaximized()) {
                showNormal();
            } else {
                showMaximized();
            }
        });
        connect(win_close_btn, &QPushButton::clicked, this, &QWidget::close);

        tb_lay->addWidget(min_btn, 0);
        tb_lay->addWidget(max_btn, 0);
        tb_lay->addWidget(win_close_btn, 0);
        root_layout->addWidget(title_bar, 0);

        // Body container
        body_panel = new QWidget(this);
        body_panel->setObjectName("stream_body_panel");
        body_panel->setAttribute(Qt::WA_StyledBackground, true);
        body_panel->setMouseTracking(true);
        QVBoxLayout *body_lay = new QVBoxLayout(body_panel);
        body_lay->setContentsMargins(6, 6, 6, 6);
        body_lay->setSpacing(6);

        canvas = new StreamVideoCanvas(body_panel);
        body_lay->addWidget(canvas, 1);

        // Bottom live API info bar
        info_bar = new QWidget(body_panel);
        info_bar->setObjectName("stream_info_bar");
        info_bar->setAttribute(Qt::WA_StyledBackground, true);
        info_bar->setMouseTracking(true);
        info_bar->setFixedHeight(38);
        QHBoxLayout *info_lay = new QHBoxLayout(info_bar);
        info_lay->setContentsMargins(12, 0, 12, 0);
        info_lay->setSpacing(14);

        source_lbl = new QLabel("Source: --", info_bar);
        source_lbl->setObjectName("stream_stat_lbl");
        res_fps_lbl = new QLabel("Resolution: --", info_bar);
        res_fps_lbl->setObjectName("stream_stat_lbl");
        fps_lbl = new QLabel("FPS: --", info_bar);
        fps_lbl->setObjectName("stream_fps_lbl");
        bitrate_lbl = new QLabel("Bitrate: -- kbps", info_bar);
        bitrate_lbl->setObjectName("stream_bitrate_lbl");
        viewers_lbl = new QLabel("Viewers: 0", info_bar);
        viewers_lbl->setObjectName("stream_viewers_lbl");

        audio_mute_btn = new QPushButton(info_bar);
        audio_mute_btn->setObjectName("stream_fs_btn");
        audio_mute_btn->setFixedSize(28, 24);
        audio_mute_btn->setCursor(Qt::PointingHandCursor);
        audio_mute_btn->setFocusPolicy(Qt::NoFocus);
        audio_mute_btn->setToolTip("Mute Stream Audio");

        audio_vol_slider = new QSlider(Qt::Horizontal, info_bar);
        audio_vol_slider->setRange(0, 100);
        audio_vol_slider->setValue(100);
        audio_vol_slider->setFixedWidth(72);
        audio_vol_slider->setCursor(Qt::PointingHandCursor);
        audio_vol_slider->setToolTip("Stream Audio Volume");

        fs_btn = new QPushButton("Fullscreen", info_bar);
        fs_btn->setObjectName("stream_fs_btn");
        fs_btn->setCursor(Qt::PointingHandCursor);
        fs_btn->setFocusPolicy(Qt::NoFocus);

        stop_btn = new QPushButton("Stop Watching", info_bar);
        stop_btn->setObjectName("stream_stop_btn");
        stop_btn->setCursor(Qt::PointingHandCursor);
        stop_btn->setFocusPolicy(Qt::NoFocus);

        info_lay->addWidget(source_lbl);
        info_lay->addWidget(res_fps_lbl);
        info_lay->addStretch(1);
        info_lay->addWidget(fps_lbl);
        info_lay->addWidget(bitrate_lbl);
        info_lay->addWidget(viewers_lbl);
        info_lay->addWidget(audio_mute_btn);
        info_lay->addWidget(audio_vol_slider);
        info_lay->addWidget(fs_btn);
        info_lay->addWidget(stop_btn);

        body_lay->addWidget(info_bar, 0);
        root_layout->addWidget(body_panel, 1);

        qApp->installEventFilter(this);
        apply_theme();

        poll_timer = new QTimer(this);
        poll_timer->setInterval(2000);
        connect(poll_timer, &QTimer::timeout, this, [this]() {
            if (isVisible() && streamer_id > 0) {
                user_request_stream_info(streamer_id);
            }
        });

        connect(fs_btn, &QPushButton::clicked, this, [this]() {
            if (isFullScreen()) {
                root_layout->setContentsMargins(2, 2, 2, 2);
                showNormal();
                title_bar->show();
                fs_btn->setText("Fullscreen");
            } else {
                root_layout->setContentsMargins(0, 0, 0, 0);
                title_bar->hide();
                showFullScreen();
                fs_btn->setText("Exit Fullscreen");
            }
        });

        connect(audio_mute_btn, &QPushButton::clicked, this, [this]() {
            audio_muted = !audio_muted;
            stream_set_audio_muted(audio_muted);
            update_audio_icon();
        });

        connect(audio_vol_slider, &QSlider::valueChanged, this, [this](int val) {
            stream_set_audio_volume(val);
            if (val == 0 && !audio_muted) {
                audio_muted = true;
                stream_set_audio_muted(true);
            } else if (val > 0 && audio_muted) {
                audio_muted = false;
                stream_set_audio_muted(false);
            }
            update_audio_icon();
        });

        connect(stop_btn, &QPushButton::clicked, this, [this]() {
            close();
        });
    }

    ~StreamViewerWindow() override {
        if (qApp) {
            qApp->removeEventFilter(this);
        }
    }

    void update_audio_icon() {
        if (!audio_mute_btn) return;
        QString icon = (audio_muted || (audio_vol_slider && audio_vol_slider->value() == 0))
            ? "speaker_off.svg" : "speaker_on.svg";
        QColor col = (audio_muted || (audio_vol_slider && audio_vol_slider->value() == 0))
            ? QColor(global_theme.destructive) : QColor(global_theme.foreground);
        audio_mute_btn->setIcon(QIcon(colored_svg(
            QCoreApplication::applicationDirPath() + "/assets/icons/" + icon, col, QSize(14, 14))));
        audio_mute_btn->setToolTip(audio_muted ? "Unmute Stream Audio" : "Mute Stream Audio");
    }

    void apply_theme() {
        setStyleSheet(get_stream_viewer_qss(theme_path));
        if (title_bar) {
            title_bar->setStyleSheet(get_title_bar_qss(theme_path));
        }
        if (audio_vol_slider) {
            audio_vol_slider->setStyleSheet(QString(
                "QSlider::groove:horizontal { border: none; height: 4px; background: %1; border-radius: 2px; }"
                "QSlider::sub-page:horizontal { background: %2; border-radius: 2px; }"
                "QSlider::handle:horizontal { background: %2; width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; }"
                "QSlider::handle:horizontal:hover { background: %3; }"
            ).arg(global_theme.input, global_theme.primary, global_theme.ring));
        }
        update_audio_icon();
    }

    void watch(uint64_t target_streamer_id, const QString &name) {
        streamer_id = target_streamer_id;
        streamer_name = name;
        last_info = stream_info_t{};
        last_local_stats = stream_local_stats_t{};
        canvas->clear_frame();
        apply_theme();
        setWindowTitle(QString("Echo Stream - %1").arg(name));
        title_lbl->setText(QString("%1's Stream").arg(name));
        refresh_stats_labels();

        stream_start_watching(streamer_id);
        poll_timer->start();
        show();
        raise();
        activateWindow();
    }

    void apply_stream_info(const stream_info_t &info) {
        if (info.streamer_id != streamer_id) return;
        last_info = info;
        if (!info.is_streaming) {
            poll_timer->stop();
            stream_stop_watching(false);
            hide();
            return;
        }
        refresh_stats_labels();
    }

    void apply_local_stats(uint64_t sid, const stream_local_stats_t &st) {
        if (sid != streamer_id) return;
        last_local_stats = st;
        refresh_stats_labels();
    }

    void apply_frame(uint64_t sid, const QImage &img) {
        if (sid != streamer_id || !isVisible()) return;
        canvas->set_frame(img);
    }

    void refresh_stats_labels() {
        QString src_text = "Screen";
        if (last_info.source_type == STREAM_SOURCE_WINDOW) src_text = "Application";
        else if (last_info.source_type == STREAM_SOURCE_CAMERA) src_text = "Camera";

        if (!last_info.title.isEmpty()) {
            title_lbl->setText(QString("%1  •  %2").arg(streamer_name, last_info.title));
        } else {
            title_lbl->setText(QString("%1's Stream").arg(streamer_name));
        }

        source_lbl->setText(QString("Source: %1").arg(src_text));

        if (last_info.width > 0 && last_info.height > 0) {
            res_fps_lbl->setText(QString("%1x%2").arg(last_info.width).arg(last_info.height));
        } else {
            res_fps_lbl->setText("Resolution: --");
        }

        fps_lbl->setText(QString("FPS: %1").arg(last_local_stats.rx_fps));

        uint32_t br = last_local_stats.rx_bitrate_kbps > 0
            ? last_local_stats.rx_bitrate_kbps
            : last_info.bitrate_kbps;
        bitrate_lbl->setText(QString("Bitrate: %1 kbps").arg(br));
        viewers_lbl->setText(QString("Viewers: %1").arg(last_info.viewer_count));
    }

private:
    void update_border_cursor(const QPoint &global_pos) {
        if (isMaximized() || isFullScreen()) {
            unsetCursor();
            return;
        }
        QPoint pos = mapFromGlobal(global_pos);
        const int border = 6;
        bool left = pos.x() <= border && pos.x() >= 0;
        bool right = pos.x() >= width() - border && pos.x() <= width();
        bool top = pos.y() <= border && pos.y() >= 0;
        bool bottom = pos.y() >= height() - border && pos.y() <= height();

        if (rect().contains(pos)) {
            if ((left && top) || (right && bottom)) setCursor(Qt::SizeFDiagCursor);
            else if ((right && top) || (left && bottom)) setCursor(Qt::SizeBDiagCursor);
            else if (left || right) setCursor(Qt::SizeHorCursor);
            else if (top || bottom) setCursor(Qt::SizeVerCursor);
            else unsetCursor();
        } else {
            unsetCursor();
        }
    }

protected:
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (!isVisible()) return QWidget::eventFilter(obj, event);
        QWidget *w = qobject_cast<QWidget*>(obj);
        if (w && (w == this || w->window() == this)) {
            switch (event->type()) {
            case QEvent::MouseMove:
            case QEvent::HoverMove:
            case QEvent::Enter:
            case QEvent::Leave:
                update_border_cursor(QCursor::pos());
                break;
            case QEvent::MouseButtonPress: {
                QMouseEvent *me = static_cast<QMouseEvent*>(event);
                if (me->button() == Qt::LeftButton && !isMaximized() && !isFullScreen() && windowHandle()) {
                    QPoint pos = mapFromGlobal(me->globalPosition().toPoint());
                    const int border = 6;
                    Qt::Edges edges;
                    if (pos.x() <= border) edges |= Qt::LeftEdge;
                    if (pos.x() >= width() - border) edges |= Qt::RightEdge;
                    if (pos.y() <= border) edges |= Qt::TopEdge;
                    if (pos.y() >= height() - border) edges |= Qt::BottomEdge;

                    bool is_btn = false;
                    for (QWidget *p = w; p && p != this; p = p->parentWidget()) {
                        if (p->inherits("QPushButton")) {
                            is_btn = true;
                            break;
                        }
                    }

                    if (edges != Qt::Edges() && !is_btn) {
                        windowHandle()->startSystemResize(edges);
                        return true;
                    }
                }
                if (obj == title_bar && me->button() == Qt::LeftButton && windowHandle()) {
                    windowHandle()->startSystemMove();
                    return true;
                }
                break;
            }
            case QEvent::MouseButtonDblClick: {
                QMouseEvent *me = static_cast<QMouseEvent*>(event);
                if (obj == title_bar && me->button() == Qt::LeftButton) {
                    if (isMaximized()) showNormal();
                    else showMaximized();
                    return true;
                }
                break;
            }
            default:
                break;
            }
        }
        return QWidget::eventFilter(obj, event);
    }

    void changeEvent(QEvent *event) override {
        if (event->type() == QEvent::WindowStateChange) {
            bool max = isMaximized();
            if (max_btn) {
#ifdef Q_OS_WIN
                max_btn->setText(max ? QString::fromUtf16(u"\uE923") : QString::fromUtf16(u"\uE922"));
#else
                max_btn->setText(max ? "❐" : "□");
#endif
            }
            if (root_layout && !isFullScreen()) {
                int m = max ? 0 : 2;
                root_layout->setContentsMargins(m, m, m, m);
            }
        }
        QWidget::changeEvent(event);
    }

    void closeEvent(QCloseEvent *event) override {
        poll_timer->stop();
        if (streamer_id > 0) {
            stream_stop_watching(true);
            streamer_id = 0;
        }
        canvas->clear_frame();
        if (isFullScreen()) {
            root_layout->setContentsMargins(2, 2, 2, 2);
            showNormal();
            title_bar->show();
            fs_btn->setText("Fullscreen");
        }
        QWidget::closeEvent(event);
    }
};

#endif // STREAM_VIEWER_H
