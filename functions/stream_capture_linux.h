#ifndef CLIENT_STREAM_CAPTURE_LINUX_H
#define CLIENT_STREAM_CAPTURE_LINUX_H

#include <QtGlobal>
#if defined(Q_OS_LINUX) || defined(__linux__)

#include <QObject>
#include <QImage>
#include <QString>
#include <QList>
#include <QSize>
#include <QRect>
#include <QProcess>
#include <QEventLoop>
#include <QTimer>
#include <QGuiApplication>
#include <QScreen>
#include <QCoreApplication>
#include <QRandomGenerator>
#include <QDebug>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusInterface>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusObjectPath>
#include <QtDBus/QDBusReply>
#include <QtDBus/QDBusUnixFileDescriptor>
#include <QtDBus/QDBusArgument>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <functional>
#include <cstring>

struct linux_window_info_t {
    quintptr window_id = 0;
    QString title;
    QSize size;
};

inline bool linux_is_wayland() {
    QString plat = QGuiApplication::platformName();
    if (plat.contains("wayland", Qt::CaseInsensitive)) return true;
    return qEnvironmentVariable("XDG_SESSION_TYPE").compare("wayland", Qt::CaseInsensitive) == 0;
}

// ============================================================================
// X11 Runtime Window Enumeration (dlopen libX11.so.6 — zero compile-time X11 dev deps)
// ============================================================================
inline QList<linux_window_info_t> linux_x11_enumerate_windows() {
    QList<linux_window_info_t> out;
    void *lib = dlopen("libX11.so.6", RTLD_LAZY);
    if (!lib) return out;

    using Display = void;
    using Window = unsigned long;
    using Atom = unsigned long;

    struct XWinAttr {
        int x, y, width, height, border_width, depth;
        void *visual;
        Window root;
        int c_class, bit_gravity, win_gravity, backing_store;
        unsigned long backing_planes, backing_pixel;
        int save_under;
        unsigned long colormap;
        int map_installed, map_state;
        long all_event_masks, your_event_mask, do_not_propagate_mask;
        int override_redirect;
        void *screen;
    };

    auto fn_open = reinterpret_cast<Display*(*)(const char*)>(dlsym(lib, "XOpenDisplay"));
    auto fn_close = reinterpret_cast<int(*)(Display*)>(dlsym(lib, "XCloseDisplay"));
    auto fn_root = reinterpret_cast<Window(*)(Display*, int)>(dlsym(lib, "XRootWindow"));
    auto fn_def_scr = reinterpret_cast<int(*)(Display*)>(dlsym(lib, "XDefaultScreen"));
    auto fn_intern = reinterpret_cast<Atom(*)(Display*, const char*, int)>(dlsym(lib, "XInternAtom"));
    auto fn_get_prop = reinterpret_cast<int(*)(Display*, Window, Atom, long, long, int, Atom, Atom*, int*, unsigned long*, unsigned long*, unsigned char**)>(dlsym(lib, "XGetWindowProperty"));
    auto fn_free = reinterpret_cast<int(*)(void*)>(dlsym(lib, "XFree"));
    auto fn_get_attr = reinterpret_cast<int(*)(Display*, Window, XWinAttr*)>(dlsym(lib, "XGetWindowAttributes"));

    if (!fn_open || !fn_close || !fn_root || !fn_def_scr || !fn_intern || !fn_get_prop || !fn_free || !fn_get_attr) {
        dlclose(lib);
        return out;
    }

    Display *dpy = fn_open(nullptr);
    if (!dpy) {
        dlclose(lib);
        return out;
    }

    Window root = fn_root(dpy, fn_def_scr(dpy));
    Atom atom_clients = fn_intern(dpy, "_NET_CLIENT_LIST", 1);
    Atom atom_wm_name = fn_intern(dpy, "_NET_WM_NAME", 1);
    Atom atom_utf8 = fn_intern(dpy, "UTF8_STRING", 1);
    Atom atom_legacy_name = fn_intern(dpy, "WM_NAME", 1);

    if (atom_clients != 0) {
        Atom actual_type = 0;
        int actual_fmt = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *data = nullptr;
        if (fn_get_prop(dpy, root, atom_clients, 0, 1024, 0, 0 /*AnyPropertyType*/,
                        &actual_type, &actual_fmt, &nitems, &bytes_after, &data) == 0 && data) {
            auto *wins = reinterpret_cast<Window*>(data);
            for (unsigned long i = 0; i < nitems; ++i) {
                Window w = wins[i];
                XWinAttr attr{};
                if (!fn_get_attr(dpy, w, &attr)) continue;
                if (attr.map_state != 2 /*IsViewable*/ || attr.width < 64 || attr.height < 64) continue;

                QString title;
                unsigned char *name_data = nullptr;
                Atom nt = 0;
                int nf = 0;
                unsigned long nn = 0, nba = 0;
                if (atom_wm_name && atom_utf8 &&
                    fn_get_prop(dpy, w, atom_wm_name, 0, 256, 0, atom_utf8, &nt, &nf, &nn, &nba, &name_data) == 0 &&
                    name_data && nn > 0) {
                    title = QString::fromUtf8(reinterpret_cast<const char*>(name_data), static_cast<int>(nn)).trimmed();
                    fn_free(name_data);
                } else if (atom_legacy_name &&
                           fn_get_prop(dpy, w, atom_legacy_name, 0, 256, 0, 0, &nt, &nf, &nn, &nba, &name_data) == 0 &&
                           name_data && nn > 0) {
                    title = QString::fromLocal8Bit(reinterpret_cast<const char*>(name_data), static_cast<int>(nn)).trimmed();
                    fn_free(name_data);
                }

                if (title.isEmpty()) continue;
                linux_window_info_t info;
                info.window_id = static_cast<quintptr>(w);
                info.title = title;
                info.size = QSize(attr.width, attr.height);
                out.append(info);
            }
            fn_free(data);
        }
    }

    fn_close(dpy);
    dlclose(lib);
    return out;
}

// ============================================================================
// Wayland xdg-desktop-portal ScreenCast + PipeWire (via GStreamer pipewiresrc)
// Works on GNOME, KDE Plasma, Sway, Hyprland, and WSLg Wayland without libpipewire-dev.
// ============================================================================
class WaylandPortalRespReceiver : public QObject {
    Q_OBJECT
public:
    uint resp_code = 2;
    QVariantMap results;
    bool got = false;
    QEventLoop *loop_ptr = nullptr;

    explicit WaylandPortalRespReceiver(QEventLoop *l, QObject *parent = nullptr)
        : QObject(parent), loop_ptr(l) {}

public slots:
    void onResponse(uint code, const QVariantMap &res) {
        resp_code = code;
        results = res;
        got = true;
        if (loop_ptr) loop_ptr->quit();
    }
};

class WaylandPortalCapturer : public QObject {
    Q_OBJECT
public:
    std::function<void(const QImage &frame)> on_frame;
    std::function<void(const QString &err)> on_error;

    explicit WaylandPortalCapturer(QObject *parent = nullptr) : QObject(parent) {}

    ~WaylandPortalCapturer() override {
        stop();
    }

    bool start(bool is_window, int target_w, int target_h, int fps, QString &err_out) {
        stop();
        cap_w = qMax(160, (target_w / 2) * 2);
        cap_h = qMax(120, (target_h / 2) * 2);

        QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            err_out = "D-Bus session bus is not available for Wayland screen capture.";
            return false;
        }

        QDBusInterface portal(
            "org.freedesktop.portal.Desktop",
            "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.ScreenCast",
            bus);
        if (!portal.isValid()) {
            err_out = "xdg-desktop-portal ScreenCast interface not available on this system.";
            return false;
        }

        auto make_token = []() {
            return QString("echo_%1").arg(QRandomGenerator::global()->generate());
        };

        auto wait_portal_response = [&](const QString &req_path, uint &resp_code, QVariantMap &results) -> bool {
            resp_code = 2;
            results.clear();
            QEventLoop loop;
            WaylandPortalRespReceiver recv(&loop);
            bus.connect("org.freedesktop.portal.Desktop", req_path,
                        "org.freedesktop.portal.Request", "Response",
                        &recv, SLOT(onResponse(uint,QVariantMap)));

            QTimer timeout;
            timeout.setSingleShot(true);
            QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
            timeout.start(60000); // Allow up to 60s for user to pick screen/window
            loop.exec();
            if (recv.got) {
                resp_code = recv.resp_code;
                results = recv.results;
            }
            return recv.got;
        };

        // 1. CreateSession
        QVariantMap create_opts;
        create_opts["handle_token"] = make_token();
        create_opts["session_handle_token"] = make_token();
        QDBusReply<QDBusObjectPath> create_rep = portal.call("CreateSession", create_opts);
        if (!create_rep.isValid()) {
            err_out = "Wayland ScreenCast CreateSession failed: " + create_rep.error().message();
            return false;
        }
        uint code = 2;
        QVariantMap res;
        if (!wait_portal_response(create_rep.value().path(), code, res) || code != 0) {
            err_out = "Wayland ScreenCast session creation was cancelled or failed.";
            return false;
        }
        session_handle = res.value("session_handle").toString();
        if (session_handle.isEmpty()) {
            err_out = "Wayland ScreenCast returned empty session handle.";
            return false;
        }

        // 2. SelectSources (types: 1 = MONITOR, 2 = WINDOW; cursor_mode: 2 = EMBEDDED)
        QVariantMap sel_opts;
        sel_opts["handle_token"] = make_token();
        sel_opts["types"] = QVariant::fromValue<uint>(is_window ? 2u : 1u);
        sel_opts["multiple"] = false;
        sel_opts["cursor_mode"] = QVariant::fromValue<uint>(2u);
        QDBusReply<QDBusObjectPath> sel_rep = portal.call(
            "SelectSources",
            QVariant::fromValue(QDBusObjectPath(session_handle)),
            sel_opts);
        if (!sel_rep.isValid() || !wait_portal_response(sel_rep.value().path(), code, res) || code != 0) {
            err_out = "Wayland SelectSources failed.";
            close_session();
            return false;
        }

        // 3. Start (opens native Wayland picker dialog)
        QVariantMap start_opts;
        start_opts["handle_token"] = make_token();
        QDBusReply<QDBusObjectPath> start_rep = portal.call(
            "Start",
            QVariant::fromValue(QDBusObjectPath(session_handle)),
            QString(""),
            start_opts);
        if (!start_rep.isValid() || !wait_portal_response(start_rep.value().path(), code, res) || code != 0) {
            err_out = "Wayland screen/window selection was cancelled.";
            close_session();
            return false;
        }

        uint32_t node_id = 0;
        if (res.contains("streams")) {
            const QDBusArgument streams_arg = res.value("streams").value<QDBusArgument>();
            streams_arg.beginArray();
            if (!streams_arg.atEnd()) {
                streams_arg.beginStructure();
                streams_arg >> node_id;
                QVariantMap props;
                streams_arg >> props;
                streams_arg.endStructure();
            }
            streams_arg.endArray();
        }
        if (node_id == 0) {
            err_out = "Wayland portal did not return a PipeWire video stream.";
            close_session();
            return false;
        }

        // 4. OpenPipeWireRemote -> file descriptor
        QDBusReply<QDBusUnixFileDescriptor> fd_rep = portal.call(
            "OpenPipeWireRemote",
            QVariant::fromValue(QDBusObjectPath(session_handle)),
            QVariantMap{});
        if (!fd_rep.isValid() || !fd_rep.value().isValid()) {
            err_out = "Failed to open PipeWire remote FD from Wayland portal.";
            close_session();
            return false;
        }

        pw_fd = ::dup(fd_rep.value().fileDescriptor());
        if (pw_fd < 0) {
            err_out = "Failed to duplicate PipeWire FD.";
            close_session();
            return false;
        }
        // Clear FD_CLOEXEC so gst-launch-1.0 inherits pw_fd
        int cur_flags = ::fcntl(pw_fd, F_GETFD);
        if (cur_flags >= 0) {
            ::fcntl(pw_fd, F_SETFD, cur_flags & ~FD_CLOEXEC);
        }

        // 5. Launch gst-launch-1.0 reading PipeWire stream -> raw BGRA frames on stdout
        frame_bytes = cap_w * cap_h * 4;
        rx_buf.clear();
        rx_buf.reserve(frame_bytes * 2);

        gst_proc = new QProcess(this);
        QStringList args;
        args << "-q"
             << "pipewiresrc"
             << QString("fd=%1").arg(pw_fd)
             << QString("path=%1").arg(node_id)
             << "do-timestamp=true"
             << "keepalive-time=1000"
             << "!" << "videorate"
             << "!" << QString("video/x-raw,framerate=%1/1").arg(qBound(5, fps, 60))
             << "!" << "videoscale" << "add-borders=true"
             << "!" << "videoconvert"
             << "!" << QString("video/x-raw,format=BGRA,width=%1,height=%2").arg(cap_w).arg(cap_h)
             << "!" << "fdsink" << "fd=1";

        connect(gst_proc, &QProcess::readyReadStandardOutput, this, [this]() {
            if (!gst_proc) return;
            rx_buf.append(gst_proc->readAllStandardOutput());
            while (rx_buf.size() >= frame_bytes) {
                QImage img(cap_w, cap_h, QImage::Format_RGB32);
                std::memcpy(img.bits(), rx_buf.constData(), static_cast<size_t>(frame_bytes));
                rx_buf.remove(0, frame_bytes);
                if (on_frame) on_frame(img);
            }
        });

        connect(gst_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            if (on_error) {
                on_error("Wayland capture requires GStreamer (gstreamer1.0-tools & gstreamer1.0-pipewire).");
            }
        });

        gst_proc->start("gst-launch-1.0", args);
        if (!gst_proc->waitForStarted(3000)) {
            err_out = "Could not start gst-launch-1.0 for Wayland PipeWire capture. Install gstreamer1.0-tools and gstreamer1.0-pipewire.";
            stop();
            return false;
        }
        return true;
    }

    void stop() {
        if (gst_proc) {
            gst_proc->disconnect();
            if (gst_proc->state() != QProcess::NotRunning) {
                gst_proc->terminate();
                if (!gst_proc->waitForFinished(1000)) {
                    gst_proc->kill();
                    gst_proc->waitForFinished(500);
                }
            }
            gst_proc->deleteLater();
            gst_proc = nullptr;
        }
        if (pw_fd >= 0) {
            ::close(pw_fd);
            pw_fd = -1;
        }
        rx_buf.clear();
        close_session();
    }

private:
    void close_session() {
        if (!session_handle.isEmpty()) {
            QDBusInterface sess(
                "org.freedesktop.portal.Desktop",
                session_handle,
                "org.freedesktop.portal.Session",
                QDBusConnection::sessionBus());
            if (sess.isValid()) {
                sess.asyncCall("Close");
            }
            session_handle.clear();
        }
    }

    QString session_handle;
    QProcess *gst_proc = nullptr;
    int pw_fd = -1;
    int cap_w = 1280;
    int cap_h = 720;
    int frame_bytes = 0;
    QByteArray rx_buf;
};

#endif // Q_OS_LINUX || __linux__
#endif // CLIENT_STREAM_CAPTURE_LINUX_H
