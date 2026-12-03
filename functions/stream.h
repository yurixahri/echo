#ifndef CLIENT_STREAM_H
#define CLIENT_STREAM_H

#include <QObject>
#include <QThread>
#include <QTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QImage>
#include <QPixmap>
#include <QScreen>
#include <QGuiApplication>
#include <QDateTime>
#include <QMap>
#include <QVector>
#include <QQueue>
#include <QCamera>
#include <QCameraDevice>
#include <QMediaDevices>
#include <QMediaCaptureSession>
#include <QVideoSink>
#include <QVideoFrame>
#include <QDebug>
#include <QMetaObject>
#include <QCoreApplication>
#include <atomic>
#include <cstring>
#include <functional>
#include <zlib.h>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include "common/types.h"
#include "utils/asn1_parser.h"
#include "functions/voice.h"
#include "functions/stream_capture_win.h"
#ifdef Q_OS_LINUX
#include "functions/stream_capture_linux.h"
#endif
#include "functions/stream_audio.h"

constexpr int STREAM_CHUNK_DATA_MAX = 1180;

struct stream_source_item_t {
    uint8_t source_type = STREAM_SOURCE_SCREEN;
    QString title;
    int screen_index = -1;
    QRect screen_phys_rect;
    quintptr window_handle = 0;
    QByteArray camera_id;
    QSize native_size;
};

struct stream_start_config_t {
    uint8_t source_type = STREAM_SOURCE_SCREEN;
    int screen_index = 0;
    QRect screen_phys_rect;
    quintptr window_handle = 0;
    QByteArray camera_id;
    QString title;
    int target_width = 1280;
    int target_height = 720;
    int fps = 30;
    int bitrate_kbps = 2000;
    bool share_audio = true;
};

struct stream_local_stats_t {
    uint32_t rx_bitrate_kbps = 0;
    uint32_t rx_fps = 0;
};

// Callbacks for UI
inline std::function<void(bool streaming, const QString &title)> on_local_stream_state_changed = nullptr;
inline std::function<void(uint64_t streamer_id, const QImage &frame)> on_stream_frame_ready = nullptr;
inline std::function<void(const stream_info_t &info)> on_stream_info_received = nullptr;
inline std::function<void(uint64_t streamer_id, const stream_local_stats_t &stats)> on_stream_local_stats = nullptr;
inline std::function<void(const QString &err)> on_stream_error = nullptr;

// Fast inline zlib helpers (Z_BEST_SPEED)
inline QByteArray stream_zlib_compress(const QByteArray &data) {
    if (data.isEmpty()) return {};
    uLongf dest_len = compressBound(static_cast<uLong>(data.size()));
    QByteArray out(static_cast<int>(dest_len) + 4, Qt::Uninitialized);
    quint32 orig_sz = static_cast<quint32>(data.size());
    out[0] = static_cast<char>((orig_sz >> 24) & 0xFF);
    out[1] = static_cast<char>((orig_sz >> 16) & 0xFF);
    out[2] = static_cast<char>((orig_sz >> 8) & 0xFF);
    out[3] = static_cast<char>(orig_sz & 0xFF);

    int res = compress2(reinterpret_cast<Bytef*>(out.data() + 4), &dest_len,
                        reinterpret_cast<const Bytef*>(data.constData()),
                        static_cast<uLong>(data.size()), Z_BEST_SPEED);
    if (res != Z_OK) return {};
    out.resize(static_cast<int>(dest_len) + 4);
    return out;
}

inline QByteArray stream_zlib_decompress(const QByteArray &packet) {
    if (packet.size() < 4) return {};
    quint32 orig_sz =
        (static_cast<quint8>(packet[0]) << 24) |
        (static_cast<quint8>(packet[1]) << 16) |
        (static_cast<quint8>(packet[2]) << 8) |
        static_cast<quint8>(packet[3]);
    if (orig_sz == 0 || orig_sz > 8 * 1024 * 1024) return {};

    QByteArray out(static_cast<int>(orig_sz), Qt::Uninitialized);
    uLongf dest_len = orig_sz;
    int res = uncompress(reinterpret_cast<Bytef*>(out.data()), &dest_len,
                         reinterpret_cast<const Bytef*>(packet.constData() + 4),
                         static_cast<uLong>(packet.size() - 4));
    if (res != Z_OK) return {};
    out.resize(static_cast<int>(dest_len));
    return out;
}

// ============================================================================
// ASN.1 Control & Stream Info API
// ============================================================================

inline void user_send_stream_state(bool is_streaming, uint8_t source_type,
                                   uint32_t width, uint32_t height,
                                   uint32_t fps, uint32_t target_bitrate_kbps,
                                   const QString &title) {
    if (!asn1_client_is_connected()) return;
    asn1_node element = nullptr;
    if (asn1_create_element(client.definitions, "ChatProtocol.ProtocolMessage", &element) != ASN1_SUCCESS) {
        return;
    }
    asn1_write_value(element, "", "stream-state-update", 1);
    asn1_write_bool(element, "stream-state-update.is-streaming", is_streaming);
    asn1_write_unsigned64(element, "stream-state-update.source-type", source_type);
    asn1_write_unsigned64(element, "stream-state-update.width", width);
    asn1_write_unsigned64(element, "stream-state-update.height", height);
    asn1_write_unsigned64(element, "stream-state-update.fps", fps);
    asn1_write_unsigned64(element, "stream-state-update.target-bitrate-kbps", target_bitrate_kbps);
    if (title.isEmpty()) {
        asn1_write_value(element, "stream-state-update.title", nullptr, 0);
    } else {
        asn1_write_string(element, "stream-state-update.title", title);
    }
    asn1_client_send_packet(element);
    asn1_delete_structure(&element);
}

inline void user_watch_stream(uint64_t streamer_id, bool watch) {
    if (!asn1_client_is_connected()) return;
    asn1_node element = nullptr;
    if (asn1_create_element(client.definitions, "ChatProtocol.ProtocolMessage", &element) != ASN1_SUCCESS) {
        return;
    }
    asn1_write_value(element, "", "stream-watch-req", 1);
    asn1_write_unsigned64(element, "stream-watch-req.streamer-id", streamer_id);
    asn1_write_bool(element, "stream-watch-req.watch", watch);
    asn1_client_send_packet(element);
    asn1_delete_structure(&element);
}

inline void user_request_stream_info(uint64_t streamer_id) {
    if (!asn1_client_is_connected() || streamer_id == 0) return;
    asn1_node element = nullptr;
    if (asn1_create_element(client.definitions, "ChatProtocol.ProtocolMessage", &element) != ASN1_SUCCESS) {
        return;
    }
    asn1_write_value(element, "", "get-stream-info-req", 1);
    asn1_write_unsigned64(element, "get-stream-info-req.streamer-id", streamer_id);
    asn1_client_send_packet(element);
    asn1_delete_structure(&element);
}

inline void receive_stream_info(asn1_node element) {
    stream_info_t info;
    info.streamer_id = asn1_read_int(element, "stream-info.streamer-id");
    info.room_id = asn1_read_int(element, "stream-info.room-id");
    info.is_streaming = asn1_read_bool(element, "stream-info.is-streaming");
    info.source_type = static_cast<uint8_t>(asn1_read_int(element, "stream-info.source-type"));
    info.width = static_cast<uint32_t>(asn1_read_int(element, "stream-info.width"));
    info.height = static_cast<uint32_t>(asn1_read_int(element, "stream-info.height"));
    info.fps = static_cast<uint32_t>(asn1_read_int(element, "stream-info.fps"));
    info.bitrate_kbps = static_cast<uint32_t>(asn1_read_int(element, "stream-info.bitrate-kbps"));
    info.viewer_count = static_cast<uint32_t>(asn1_read_int(element, "stream-info.viewer-count"));
    info.title = asn1_read_string(element, "stream-info.title");

    if (on_stream_info_received) {
        on_stream_info_received(info);
    }
}

// ============================================================================
// Source Enumeration & Flicker-Free Capture Helpers (Screen / Window / Camera)
// ============================================================================

inline QList<stream_source_item_t> stream_enumerate_screens() {
    QList<stream_source_item_t> list;
#ifdef Q_OS_WIN
    struct MonCtx {
        QList<stream_source_item_t> *out;
        int idx = 0;
    } ctx{ &list, 0 };

    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
        auto *c = reinterpret_cast<MonCtx*>(lParam);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            int x = mi.rcMonitor.left;
            int y = mi.rcMonitor.top;
            int w = mi.rcMonitor.right - mi.rcMonitor.left;
            int h = mi.rcMonitor.bottom - mi.rcMonitor.top;
            if (w > 0 && h > 0) {
                stream_source_item_t item;
                item.source_type = STREAM_SOURCE_SCREEN;
                item.screen_index = c->idx;
                item.screen_phys_rect = QRect(x, y, w, h);
                item.native_size = QSize(w, h);
                QString dev = QString::fromWCharArray(mi.szDevice).trimmed();
                bool is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                item.title = QString("Screen %1 (%2x%3)%4")
                    .arg(c->idx + 1).arg(w).arg(h)
                    .arg(is_primary ? " - Primary" : "");
                if (!dev.isEmpty() && !is_primary) {
                    item.title += " " + dev;
                }
                c->out->append(item);
                c->idx++;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
#else
    const QList<QScreen*> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        QScreen *s = screens[i];
        if (!s) continue;
        stream_source_item_t item;
        item.source_type = STREAM_SOURCE_SCREEN;
        item.screen_index = i;
        item.screen_phys_rect = s->geometry();
        item.native_size = s->size();
        item.title = QString("Screen %1 (%2x%3)").arg(i + 1).arg(s->size().width()).arg(s->size().height());
        list.append(item);
    }
#endif
    return list;
}

inline QList<stream_source_item_t> stream_enumerate_windows() {
    QList<stream_source_item_t> list;
#ifdef Q_OS_WIN
    struct EnumCtx {
        QList<stream_source_item_t> *out;
    } ctx{ &list };

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        LONG ex_style = GetWindowLongW(hwnd, GWL_EXSTYLE);
        if (ex_style & WS_EX_TOOLWINDOW) return TRUE;

        int len = GetWindowTextLengthW(hwnd);
        if (len <= 0) return TRUE;

        RECT rc{};
        if (!GetWindowRect(hwnd, &rc)) return TRUE;
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 80 || h < 60) return TRUE;

        std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
        GetWindowTextW(hwnd, buf.data(), len + 1);
        QString title = QString::fromWCharArray(buf.c_str()).trimmed();
        if (title.isEmpty() || title == "Program Manager" || title == "Settings") {
            return TRUE;
        }

        auto *c = reinterpret_cast<EnumCtx*>(lParam);
        stream_source_item_t item;
        item.source_type = STREAM_SOURCE_WINDOW;
        item.window_handle = reinterpret_cast<quintptr>(hwnd);
        item.title = title;
        item.native_size = QSize(w, h);
        c->out->append(item);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
#elif defined(Q_OS_LINUX)
    if (linux_is_wayland()) {
        stream_source_item_t item;
        item.source_type = STREAM_SOURCE_WINDOW;
        item.window_handle = 1; // Portal picker chooses actual window
        item.title = "Wayland Window Picker (xdg-desktop-portal)";
        item.native_size = QSize(1280, 720);
        list.append(item);
    } else {
        const auto wins = linux_x11_enumerate_windows();
        for (const auto &w : wins) {
            stream_source_item_t item;
            item.source_type = STREAM_SOURCE_WINDOW;
            item.window_handle = w.window_id;
            item.title = w.title;
            item.native_size = w.size;
            list.append(item);
        }
    }
#endif
    return list;
}

inline QList<stream_source_item_t> stream_enumerate_cameras() {
    QList<stream_source_item_t> list;
    const QList<QCameraDevice> cams = QMediaDevices::videoInputs();
    for (const QCameraDevice &cam : cams) {
        stream_source_item_t item;
        item.source_type = STREAM_SOURCE_CAMERA;
        item.camera_id = cam.id();
        item.title = cam.description().trimmed();
        if (item.title.isEmpty()) item.title = "Camera";
        item.native_size = QSize(1280, 720);
        list.append(item);
    }
    return list;
}

#ifdef Q_OS_WIN
// High-speed 60 FPS DXGI Desktop Duplication capture (GPU VRAM -> Staging Texture)
struct dxgi_duplicator_t {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    IDXGIOutputDuplication *dupl = nullptr;
    ID3D11Texture2D *staging_tex = nullptr;
    HMONITOR current_monitor = nullptr;
    QRect output_rect;
    int staging_w = 0;
    int staging_h = 0;
    QImage cached_screen;
    bool initialized = false;

    void release() {
        if (staging_tex) { staging_tex->Release(); staging_tex = nullptr; }
        if (dupl) { dupl->Release(); dupl = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (device) { device->Release(); device = nullptr; }
        current_monitor = nullptr;
        output_rect = QRect();
        staging_w = 0;
        staging_h = 0;
        initialized = false;
    }

    ~dxgi_duplicator_t() { release(); }

    bool init_for_monitor(HMONITOR target_mon) {
        if (initialized && current_monitor == target_mon && dupl && device && ctx) {
            return true;
        }
        release();
        if (!target_mon) return false;

        IDXGIFactory1 *factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
            return false;
        }

        IDXGIAdapter1 *found_adapter = nullptr;
        IDXGIOutput *found_output = nullptr;
        DXGI_OUTPUT_DESC found_desc{};

        for (UINT ai = 0; ; ++ai) {
            IDXGIAdapter1 *adapter = nullptr;
            if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            for (UINT oi = 0; ; ++oi) {
                IDXGIOutput *output = nullptr;
                if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_OUTPUT_DESC desc{};
                if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == target_mon) {
                    found_adapter = adapter;
                    found_output = output;
                    found_desc = desc;
                    break;
                }
                output->Release();
            }
            if (found_output) break;
            adapter->Release();
        }
        factory->Release();

        if (!found_adapter || !found_output) {
            if (found_output) found_output->Release();
            if (found_adapter) found_adapter->Release();
            return false;
        }

        D3D_FEATURE_LEVEL fl_out = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDevice(
            found_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            0, nullptr, 0, D3D11_SDK_VERSION,
            &device, &fl_out, &ctx);

        IDXGIOutput1 *output1 = nullptr;
        if (SUCCEEDED(hr) && device) {
            hr = found_output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1));
        }
        if (SUCCEEDED(hr) && output1) {
            hr = output1->DuplicateOutput(device, &dupl);
        }

        if (output1) output1->Release();
        found_output->Release();
        found_adapter->Release();

        if (FAILED(hr) || !dupl) {
            release();
            return false;
        }

        current_monitor = target_mon;
        output_rect = QRect(
            found_desc.DesktopCoordinates.left,
            found_desc.DesktopCoordinates.top,
            found_desc.DesktopCoordinates.right - found_desc.DesktopCoordinates.left,
            found_desc.DesktopCoordinates.bottom - found_desc.DesktopCoordinates.top);
        initialized = true;
        return true;
    }

    bool acquire_frame(QImage &out_screen, bool &got_new_frame, bool &access_lost) {
        got_new_frame = false;
        access_lost = false;
        if (!initialized || !dupl || !device || !ctx) return false;

        DXGI_OUTDUPL_FRAME_INFO frame_info{};
        IDXGIResource *desktop_res = nullptr;
        HRESULT hr = dupl->AcquireNextFrame(0, &frame_info, &desktop_res);

        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            if (!cached_screen.isNull()) {
                out_screen = cached_screen;
                return true;
            }
            return false;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            access_lost = true;
            release();
            return false;
        }
        if (FAILED(hr) || !desktop_res) {
            return false;
        }

        ID3D11Texture2D *frame_tex = nullptr;
        hr = desktop_res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&frame_tex));
        desktop_res->Release();
        if (FAILED(hr) || !frame_tex) {
            dupl->ReleaseFrame();
            return false;
        }

        D3D11_TEXTURE2D_DESC desc{};
        frame_tex->GetDesc(&desc);
        int w = static_cast<int>(desc.Width);
        int h = static_cast<int>(desc.Height);

        if (!staging_tex || staging_w != w || staging_h != h) {
            if (staging_tex) { staging_tex->Release(); staging_tex = nullptr; }
            D3D11_TEXTURE2D_DESC sdesc{};
            sdesc.Width = desc.Width;
            sdesc.Height = desc.Height;
            sdesc.MipLevels = 1;
            sdesc.ArraySize = 1;
            sdesc.Format = desc.Format;
            sdesc.SampleDesc.Count = 1;
            sdesc.Usage = D3D11_USAGE_STAGING;
            sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&sdesc, nullptr, &staging_tex)) || !staging_tex) {
                frame_tex->Release();
                dupl->ReleaseFrame();
                return false;
            }
            staging_w = w;
            staging_h = h;
        }

        ctx->CopyResource(staging_tex, frame_tex);
        frame_tex->Release();
        dupl->ReleaseFrame();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(staging_tex, 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }

        if (cached_screen.width() != w || cached_screen.height() != h || cached_screen.format() != QImage::Format_RGB32) {
            cached_screen = QImage(w, h, QImage::Format_RGB32);
        }

        const uint8_t *src = reinterpret_cast<const uint8_t*>(mapped.pData);
        const int row_bytes = w * 4;
        if (static_cast<int>(mapped.RowPitch) == cached_screen.bytesPerLine() &&
            row_bytes == cached_screen.bytesPerLine()) {
            std::memcpy(cached_screen.bits(), src, static_cast<size_t>(row_bytes) * static_cast<size_t>(h));
        } else {
            for (int y = 0; y < h; ++y) {
                std::memcpy(cached_screen.scanLine(y), src + static_cast<size_t>(y) * mapped.RowPitch, static_cast<size_t>(row_bytes));
            }
        }
        ctx->Unmap(staging_tex, 0);

        got_new_frame = true;
        out_screen = cached_screen;
        return true;
    }

    // GPU fast-path: scale & convert BGRA -> NV12 directly in VRAM via D3D11 VideoProcessor
    bool acquire_to_nv12(d3d11_gpu_nv12_scaler_t &scaler, int dst_w, int dst_h,
                         AVFrame *dst_nv12, bool &got_new_frame, bool &access_lost) {
        got_new_frame = false;
        access_lost = false;
        if (!initialized || !dupl || !device || !ctx) return false;

        DXGI_OUTDUPL_FRAME_INFO frame_info{};
        IDXGIResource *desktop_res = nullptr;
        HRESULT hr = dupl->AcquireNextFrame(0, &frame_info, &desktop_res);

        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            return true; // No new screen update; caller can reuse previous NV12 frame
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            access_lost = true;
            release();
            return false;
        }
        if (FAILED(hr) || !desktop_res) {
            return false;
        }

        ID3D11Texture2D *frame_tex = nullptr;
        hr = desktop_res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&frame_tex));
        desktop_res->Release();
        if (FAILED(hr) || !frame_tex) {
            dupl->ReleaseFrame();
            return false;
        }

        bool ok = scaler.convert_to_nv12_frame(device, ctx, frame_tex, dst_w, dst_h, dst_nv12);
        frame_tex->Release();
        dupl->ReleaseFrame();
        got_new_frame = ok;
        return ok;
    }
};

struct win_capture_surface_t {
    HDC hdc_mem = nullptr;
    HBITMAP hbm = nullptr;
    HGDIOBJ old_obj = nullptr;
    void *bits = nullptr;
    int width = 0;
    int height = 0;

    void release() {
        if (hdc_mem && old_obj) {
            SelectObject(hdc_mem, old_obj);
            old_obj = nullptr;
        }
        if (hbm) { DeleteObject(hbm); hbm = nullptr; }
        if (hdc_mem) { DeleteDC(hdc_mem); hdc_mem = nullptr; }
        bits = nullptr;
        width = 0;
        height = 0;
    }

    ~win_capture_surface_t() { release(); }

    bool ensure(HDC ref_dc, int w, int h) {
        if (hdc_mem && hbm && bits && width == w && height == h) return true;
        release();
        hdc_mem = CreateCompatibleDC(ref_dc);
        if (!hdc_mem) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        hbm = CreateDIBSection(hdc_mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hbm || !bits) {
            release();
            return false;
        }
        old_obj = SelectObject(hdc_mem, hbm);
        width = w;
        height = h;
        return true;
    }
};

// Check whether target window is visible on screen without another opaque window covering it
inline bool stream_window_is_unoccluded(HWND hwnd, const RECT &target_rc) {
    HWND fg = GetForegroundWindow();
    if (fg == hwnd || (fg && GetAncestor(fg, GA_ROOTOWNER) == hwnd)) {
        return true;
    }
    RECT inter{};
    for (HWND above = GetWindow(hwnd, GW_HWNDPREV); above != nullptr; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above)) continue;
        LONG ex = GetWindowLongW(above, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) continue;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
            continue;
        }
        RECT arc{};
        if (FAILED(DwmGetWindowAttribute(above, DWMWA_EXTENDED_FRAME_BOUNDS, &arc, sizeof(arc)))) {
            if (!GetWindowRect(above, &arc)) continue;
        }
        if ((arc.right - arc.left) < 16 || (arc.bottom - arc.top) < 16) continue;
        if (IntersectRect(&inter, &target_rc, &arc)) {
            return false;
        }
    }
    return true;
}

// Flicker-free screen capture using reusable DIB + SRCCOPY only + software cursor compositing
inline QImage stream_capture_screen_win32(const QRect &phys_rect, bool &device_lost, win_capture_surface_t *cache = nullptr) {
    device_lost = false;
    if (!phys_rect.isValid() || phys_rect.width() <= 0 || phys_rect.height() <= 0) {
        device_lost = true;
        return {};
    }

    POINT pt_center{ phys_rect.x() + phys_rect.width() / 2, phys_rect.y() + phys_rect.height() / 2 };
    if (!MonitorFromPoint(pt_center, MONITOR_DEFAULTTONULL)) {
        device_lost = true;
        return {};
    }

    int x = phys_rect.x();
    int y = phys_rect.y();
    int w = phys_rect.width();
    int h = phys_rect.height();

    HDC hdc_screen = GetDC(nullptr);
    if (!hdc_screen) return {};

    win_capture_surface_t local_surf;
    win_capture_surface_t &surf = cache ? *cache : local_surf;
    if (!surf.ensure(hdc_screen, w, h)) {
        ReleaseDC(nullptr, hdc_screen);
        return {};
    }

    BOOL ok = BitBlt(surf.hdc_mem, 0, 0, w, h, hdc_screen, x, y, SRCCOPY);
    if (ok) {
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
            int cx = ci.ptScreenPos.x - x;
            int cy = ci.ptScreenPos.y - y;
            if (cx >= -64 && cx < w + 64 && cy >= -64 && cy < h + 64) {
                ICONINFO ii{};
                if (GetIconInfo(ci.hCursor, &ii)) {
                    DrawIconEx(surf.hdc_mem,
                               cx - static_cast<int>(ii.xHotspot),
                               cy - static_cast<int>(ii.yHotspot),
                               ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                    if (ii.hbmMask) DeleteObject(ii.hbmMask);
                    if (ii.hbmColor) DeleteObject(ii.hbmColor);
                }
            }
        }
    }

    ReleaseDC(nullptr, hdc_screen);
    if (!ok) return {};
    // Non-owning wrapper when using persistent cache (valid until next capture on encoder thread)
    return cache
        ? QImage(reinterpret_cast<const uchar*>(surf.bits), w, h, w * 4, QImage::Format_RGB32)
        : QImage(reinterpret_cast<const uchar*>(surf.bits), w, h, w * 4, QImage::Format_RGB32).copy();
}
#endif

inline QImage stream_capture_window_image(quintptr window_handle, bool &window_closed, bool &is_minimized
#ifdef Q_OS_WIN
                                          , win_capture_surface_t *cache = nullptr
#endif
) {
    window_closed = false;
    is_minimized = false;
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(window_handle);
    if (!hwnd || !IsWindow(hwnd)) {
        window_closed = true;
        return {};
    }
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        is_minimized = true;
        return {};
    }

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(hwnd, &rc)) return {};
    }
    int x = rc.left;
    int y = rc.top;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return {};

    // Capture live from DWM desktop whenever the window is visible & unoccluded (even if unfocused!)
    if (stream_window_is_unoccluded(hwnd, rc)) {
        bool dummy_lost = false;
        QImage desktop_crop = stream_capture_screen_win32(QRect(x, y, w, h), dummy_lost, cache);
        if (!desktop_crop.isNull()) {
            return desktop_crop;
        }
    }

    // Fallback when covered by another window: PrintWindow (PW_RENDERFULLCONTENT)
    RECT wrc{};
    if (!GetWindowRect(hwnd, &wrc)) return {};
    int ww = wrc.right - wrc.left;
    int wh = wrc.bottom - wrc.top;
    if (ww <= 0 || wh <= 0) return {};

    HDC hdc_win = GetWindowDC(hwnd);
    if (!hdc_win) return {};

    win_capture_surface_t local_surf;
    win_capture_surface_t &surf = cache ? *cache : local_surf;
    if (!surf.ensure(hdc_win, ww, wh)) {
        ReleaseDC(hwnd, hdc_win);
        return {};
    }

    constexpr UINT kPwRenderFullContent = 0x00000002;
    BOOL ok = PrintWindow(hwnd, surf.hdc_mem, kPwRenderFullContent);
    if (!ok) ok = PrintWindow(hwnd, surf.hdc_mem, 0);
    if (!ok) ok = BitBlt(surf.hdc_mem, 0, 0, ww, wh, hdc_win, 0, 0, SRCCOPY);

    ReleaseDC(hwnd, hdc_win);
    if (!ok) return {};
    return cache
        ? QImage(reinterpret_cast<const uchar*>(surf.bits), ww, wh, ww * 4, QImage::Format_RGB32)
        : QImage(reinterpret_cast<const uchar*>(surf.bits), ww, wh, ww * 4, QImage::Format_RGB32).copy();
#else
    Q_UNUSED(window_handle);
    return {};
#endif
}

// Forward declaration for device-lost recovery
inline void stream_stop_local(bool notify_server = true);

// ============================================================================
// FFmpeg Encoder + Capture Worker (Dedicated Thread)
// ============================================================================

struct stream_encoder_engine_t {
    QThread thread;
    QObject *context = nullptr;
    QTimer *worker_capture_timer = nullptr;
    AVCodecContext *codec_ctx = nullptr;
    SwsContext *sws_ctx = nullptr;
    AVFrame *yuv_frame = nullptr;
    AVPacket *pkt = nullptr;

    int enc_w = 0;
    int enc_h = 0;
    int src_w = 0;
    int src_h = 0;
    int fps = 30;
    int bitrate_kbps = 2000;
    uint8_t codec_id = STREAM_CODEC_H264;
    uint8_t source_type = STREAM_SOURCE_SCREEN;
    int sws_flags = SWS_FAST_BILINEAR;
    QString capture_mode = "auto";
    QRect screen_phys_rect;
    quintptr window_handle = 0;
    int64_t pts = 0;
    uint32_t frame_id = 0;
    qint64 tx_stats_start_ms = 0;
    uint64_t tx_stats_bytes = 0;
    uint32_t tx_stats_frames = 0;
    qint64 last_minimized_hold_ms = 0;
    qint64 last_valid_save_ms = 0;
    QImage last_valid_frame;
    SwsContext *preview_sws_ctx = nullptr;
    bool has_nv12_frame = false;
    QByteArray cached_sps_pps;
#ifdef Q_OS_WIN
    d3d11_gpu_nv12_scaler_t gpu_scaler;
    wgc_window_capturer_t wgc_capturer;
    dxgi_duplicator_t dxgi_dupl;
    win_capture_surface_t capture_surface;
#endif

    std::atomic<bool> active{false};
    std::atomic<bool> busy{false};
    std::atomic<bool> force_keyframe{true};
    std::atomic<bool> self_preview_active{false};
    std::atomic<uint64_t> local_user_id{0};

    stream_encoder_engine_t() {
        thread.setObjectName("StreamEncoder");
        context = new QObject();
        context->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
        thread.start();
    }

    ~stream_encoder_engine_t() {
        shutdown();
    }

    void close_codec_on_thread() {
        if (worker_capture_timer) {
            worker_capture_timer->stop();
            delete worker_capture_timer;
            worker_capture_timer = nullptr;
        }
        if (sws_ctx) { sws_freeContext(sws_ctx); sws_ctx = nullptr; }
        if (preview_sws_ctx) { sws_freeContext(preview_sws_ctx); preview_sws_ctx = nullptr; }
        if (yuv_frame) { av_frame_free(&yuv_frame); yuv_frame = nullptr; }
        if (pkt) { av_packet_free(&pkt); pkt = nullptr; }
        if (codec_ctx) { avcodec_free_context(&codec_ctx); codec_ctx = nullptr; }
#ifdef Q_OS_WIN
        wgc_capturer.release();
        gpu_scaler.release();
        dxgi_dupl.release();
        capture_surface.release();
#endif
        has_nv12_frame = false;
        cached_sps_pps.clear();
        last_valid_frame = QImage();
        last_valid_save_ms = 0;
        tx_stats_start_ms = 0;
        tx_stats_bytes = 0;
        tx_stats_frames = 0;
        src_w = 0;
        src_h = 0;
        pts = 0;
    }

    bool open_codec_on_thread(const stream_start_config_t &cfg, QString &err) {
        close_codec_on_thread();
        enc_w = (cfg.target_width / 2) * 2;
        enc_h = (cfg.target_height / 2) * 2;
        if (enc_w < 160) enc_w = 160;
        if (enc_h < 120) enc_h = 120;
        fps = qBound(5, cfg.fps, 60);
        bitrate_kbps = qBound(300, cfg.bitrate_kbps, 12000);
        source_type = cfg.source_type;
        screen_phys_rect = cfg.screen_phys_rect;
        window_handle = cfg.window_handle;

        QString pref_encoder = "auto";
        QString pref_rc = "cbr";
        QString pref_quality = "balanced";
        int pref_gop_sec = 2;
        QString pref_profile = "main";
        bool pref_filler = false;
        int pref_qp = 18;
        int pref_threads = 4;
        QString pref_capture = "auto";
        QString pref_scale = "fast_bilinear";
        QString pref_extra_params;
        {
            QReadLocker lk(&config.lock);
            pref_encoder = config.stream_encoder;
            pref_rc = config.stream_rate_control;
            pref_quality = config.stream_quality_preset;
            pref_gop_sec = qBound(1, config.stream_gop_seconds, 10);
            pref_profile = config.stream_profile;
            pref_filler = config.stream_filler_data;
            pref_qp = qBound(10, config.stream_qpmin, 35);
            pref_threads = qBound(0, config.stream_threads, 16);
            pref_capture = config.stream_capture_mode;
            pref_scale = config.stream_scale_filter;
            pref_extra_params = config.stream_extra_x264_params.trimmed();
        }

        capture_mode = pref_capture;
        if (pref_scale == "point") sws_flags = SWS_POINT;
        else if (pref_scale == "bilinear") sws_flags = SWS_BILINEAR;
        else sws_flags = SWS_FAST_BILINEAR;

        int vbv_buf_kbps = qMax(500, bitrate_kbps);
        int gop_frames = qMax(fps, fps * pref_gop_sec);

        auto try_open_encoder = [&](const QString &enc_name) -> bool {
            const AVCodec *c = nullptr;
            uint8_t cid = STREAM_CODEC_H264;
            if (enc_name == "mpeg4") {
                c = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
                cid = STREAM_CODEC_MPEG4;
            } else {
                c = avcodec_find_encoder_by_name(enc_name.toUtf8().constData());
                cid = STREAM_CODEC_H264;
            }
            if (!c) return false;

            AVCodecContext *ctx = avcodec_alloc_context3(c);
            if (!ctx) return false;

            bool is_hw = (enc_name == "h264_amf" || enc_name == "h264_nvenc" || enc_name == "h264_qsv");
            ctx->width = enc_w;
            ctx->height = enc_h;
            ctx->time_base = AVRational{1, fps};
            ctx->framerate = AVRational{fps, 1};
            // All H.264 encoders (AMD AMF, NVENC, QSV, libx264) accept NV12 natively -> enables GPU NV12 fast-path!
            ctx->pix_fmt = (cid == STREAM_CODEC_H264) ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
            ctx->bit_rate = static_cast<int64_t>(bitrate_kbps) * 1000LL;
            ctx->rc_max_rate = (pref_rc == "cbr") ? ctx->bit_rate : (ctx->bit_rate * 11 / 10);
            ctx->rc_buffer_size = static_cast<int>(vbv_buf_kbps * 1000);
            ctx->gop_size = gop_frames;
            ctx->keyint_min = 1;
            ctx->max_b_frames = 0;
            if (!is_hw && pref_threads > 0) {
                ctx->thread_count = pref_threads;
                ctx->thread_type = FF_THREAD_SLICE;
            }

            if (enc_name == "h264_amf") {
                // OBS-style AMD AMF H.264 configuration with strict CBR/HRD cap
                av_opt_set(ctx->priv_data, "usage", "lowlatency", 0);
                av_opt_set(ctx->priv_data, "quality", pref_quality.toUtf8().constData(), 0); // speed / balanced / quality
                QString amf_rc = (pref_rc == "cqp") ? "cqp" : (pref_rc == "vbr" ? "vbr_peak" : "cbr");
                av_opt_set(ctx->priv_data, "rc", amf_rc.toUtf8().constData(), 0);
                if (pref_rc == "cqp") {
                    QString qstr = QString::number(pref_qp);
                    av_opt_set(ctx->priv_data, "qp_i", qstr.toUtf8().constData(), 0);
                    av_opt_set(ctx->priv_data, "qp_p", qstr.toUtf8().constData(), 0);
                } else {
                    int64_t max_au_bits = (ctx->bit_rate * 3) / qMax(1, fps);
                    av_opt_set_int(ctx->priv_data, "max_au_size", max_au_bits, 0);
                }
                QString amf_prof = (pref_profile == "baseline") ? "constrained_baseline" : pref_profile;
                av_opt_set(ctx->priv_data, "profile", amf_prof.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "header_insertion_mode", "idr", 0);
                av_opt_set(ctx->priv_data, "gops_per_idr", "1", 0);
                av_opt_set(ctx->priv_data, "filler_data", pref_filler ? "true" : "false", 0);
                av_opt_set(ctx->priv_data, "enforce_hrd", (pref_rc != "cqp") ? "true" : "false", 0);
                av_opt_set(ctx->priv_data, "vbaq", "false", 0);
                av_opt_set(ctx->priv_data, "preanalysis", "false", 0);
            } else if (enc_name == "h264_nvenc") {
                QString nv_preset = (pref_quality == "speed") ? "p1" : (pref_quality == "quality" ? "p4" : "p2");
                av_opt_set(ctx->priv_data, "preset", nv_preset.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "tune", "ull", 0);
                QString nv_rc = (pref_rc == "cqp") ? "constqp" : (pref_rc == "vbr" ? "vbr" : "cbr");
                av_opt_set(ctx->priv_data, "rc", nv_rc.toUtf8().constData(), 0);
                if (pref_rc == "cqp") {
                    av_opt_set(ctx->priv_data, "qp", QString::number(pref_qp).toUtf8().constData(), 0);
                }
                av_opt_set(ctx->priv_data, "profile", pref_profile.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "zerolatency", "1", 0);
                av_opt_set(ctx->priv_data, "forced-idr", "1", 0);
            } else if (enc_name == "h264_qsv") {
                QString qsv_preset = (pref_quality == "speed") ? "veryfast" : (pref_quality == "quality" ? "fast" : "faster");
                av_opt_set(ctx->priv_data, "preset", qsv_preset.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "profile", pref_profile.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "forced_idr", "1", 0);
            } else if (enc_name == "libx264") {
                QString x264_preset = (pref_quality == "speed") ? "ultrafast"
                    : (pref_quality == "quality" ? "veryfast" : "superfast");
                av_opt_set(ctx->priv_data, "preset", x264_preset.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
                av_opt_set(ctx->priv_data, "profile", pref_profile.toUtf8().constData(), 0);
                av_opt_set(ctx->priv_data, "forced-idr", "1", 0);
                QString x264_params;
                if (pref_rc == "cqp") {
                    x264_params = QString("qp=%1:keyint=%2:min-keyint=1:scenecut=0:repeat-headers=1:annexb=1:intra-refresh=0")
                        .arg(pref_qp).arg(gop_frames);
                } else {
                    int maxrate = (pref_rc == "cbr") ? bitrate_kbps : (bitrate_kbps * 3 / 2);
                    x264_params = QString("bitrate=%1:vbv-maxrate=%2:vbv-bufsize=%3:keyint=%4:min-keyint=1:scenecut=0:repeat-headers=1:annexb=1:intra-refresh=0:nal-hrd=%5")
                        .arg(bitrate_kbps)
                        .arg(maxrate)
                        .arg(vbv_buf_kbps)
                        .arg(gop_frames)
                        .arg((pref_rc == "cbr" && pref_filler) ? "cbr" : "none");
                }
                if (pref_threads > 0) {
                    x264_params += QString(":threads=%1").arg(pref_threads);
                }
                if (!pref_extra_params.isEmpty()) {
                    x264_params += ":" + pref_extra_params;
                }
                av_opt_set(ctx->priv_data, "x264-params", x264_params.toUtf8().constData(), 0);
            }

            if (avcodec_open2(ctx, c, nullptr) < 0) {
                avcodec_free_context(&ctx);
                return false;
            }
            codec_ctx = ctx;
            codec_id = cid;
            qDebug() << "Stream encoder opened:" << enc_name
                     << "rc:" << pref_rc << "quality:" << pref_quality
                     << "bitrate:" << bitrate_kbps << "kbps";
            return true;
        };

        QStringList candidates;
        if (pref_encoder != "auto" && !pref_encoder.isEmpty()) {
            candidates << pref_encoder;
        } else {
            candidates << "h264_nvenc" << "h264_amf" << "h264_qsv";
        }
        candidates << "libx264" << "mpeg4";
        candidates.removeDuplicates();

        bool opened_ok = false;
        for (const QString &cand : candidates) {
            if (try_open_encoder(cand)) {
                opened_ok = true;
                break;
            }
        }
        if (!opened_ok || !codec_ctx) {
            err = "Failed to open FFmpeg video encoder.";
            return false;
        }

        yuv_frame = av_frame_alloc();
        yuv_frame->format = codec_ctx->pix_fmt;
        yuv_frame->width = enc_w;
        yuv_frame->height = enc_h;
        if (av_frame_get_buffer(yuv_frame, 32) < 0) {
            close_codec_on_thread();
            err = "Failed to allocate FFmpeg video frame buffer.";
            return false;
        }

        pkt = av_packet_alloc();
        pts = 0;
        frame_id = 0;
        force_keyframe.store(true);

#ifdef Q_OS_WIN
        // Run 60 FPS WGC (per-window, zero overlap) / DXGI + GPU D3D11 NV12 scaler on encoder thread!
        if (source_type == STREAM_SOURCE_SCREEN || source_type == STREAM_SOURCE_WINDOW) {
            worker_capture_timer = new QTimer(context);
            worker_capture_timer->setTimerType(Qt::PreciseTimer);
            int interval_ms = qMax(10, 1000 / fps);
            QObject::connect(worker_capture_timer, &QTimer::timeout, context, [this]() {
                if (!active.load()) return;
                QImage frame;
                bool lost = false;
                bool minimized = false;
                bool gpu_nv12_ready = false;
                bool can_use_gpu_nv12 = (capture_mode != "gdi" && codec_ctx && codec_ctx->pix_fmt == AV_PIX_FMT_NV12);
                qint64 now_ms = QDateTime::currentMSecsSinceEpoch();

                if (source_type == STREAM_SOURCE_SCREEN) {
                    POINT pt_center{ screen_phys_rect.x() + screen_phys_rect.width() / 2,
                                     screen_phys_rect.y() + screen_phys_rect.height() / 2 };
                    HMONITOR hmon = MonitorFromPoint(pt_center, MONITOR_DEFAULTTONULL);
                    if (!hmon) {
                        lost = true;
                    } else if (capture_mode == "gdi") {
                        frame = stream_capture_screen_win32(screen_phys_rect, lost, &capture_surface);
                    } else {
                        bool got_new = false;
                        bool access_lost = false;
                        if (can_use_gpu_nv12 && dxgi_dupl.init_for_monitor(hmon) &&
                            dxgi_dupl.acquire_to_nv12(gpu_scaler, enc_w, enc_h, yuv_frame, got_new, access_lost)) {
                            if (got_new) has_nv12_frame = true;
                            gpu_nv12_ready = has_nv12_frame;
                        } else if (dxgi_dupl.init_for_monitor(hmon) &&
                                   dxgi_dupl.acquire_frame(frame, got_new, access_lost)) {
                            // CPU sws_scale fallback
                        } else {
                            if (access_lost) {
                                gpu_scaler.release();
                                dxgi_dupl.release();
                            }
                            if (capture_mode != "dxgi") {
                                frame = stream_capture_screen_win32(screen_phys_rect, lost, &capture_surface);
                            }
                        }
                    }
                } else if (source_type == STREAM_SOURCE_WINDOW) {
                    HWND hwnd = reinterpret_cast<HWND>(window_handle);
                    if (!hwnd || !IsWindow(hwnd)) {
                        lost = true;
                    } else if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
                        minimized = true;
                    } else if (capture_mode == "gdi") {
                        frame = stream_capture_window_image(window_handle, lost, minimized, &capture_surface);
                    } else {
                        // Primary: Windows Graphics Capture (per-HWND GPU capture -> ZERO overlapping windows!)
                        bool got_new = false;
                        if (can_use_gpu_nv12 && wgc_capturer.init_for_window(hwnd) &&
                            wgc_capturer.capture_to_nv12(gpu_scaler, enc_w, enc_h, yuv_frame, got_new)) {
                            if (got_new) has_nv12_frame = true;
                            gpu_nv12_ready = has_nv12_frame;
                        } else {
                            // Fallback if WGC unavailable: DXGI crop -> GDI PrintWindow
                            RECT rc{};
                            if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
                                GetWindowRect(hwnd, &rc);
                            }
                            int ww = rc.right - rc.left;
                            int wh = rc.bottom - rc.top;
                            if (ww > 0 && wh > 0) {
                                HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                                QImage full_mon;
                                bool access_lost = false;
                                if (hmon && dxgi_dupl.init_for_monitor(hmon) &&
                                    dxgi_dupl.acquire_frame(full_mon, got_new, access_lost) &&
                                    !full_mon.isNull()) {
                                    QRect mon_rc = dxgi_dupl.output_rect;
                                    QRect rel_rc(rc.left - mon_rc.left(), rc.top - mon_rc.top(), ww, wh);
                                    QRect clamped = rel_rc.intersected(QRect(0, 0, full_mon.width(), full_mon.height()));
                                    if (clamped.width() >= 16 && clamped.height() >= 16) {
                                        const uchar *ptr = full_mon.constScanLine(clamped.y()) + clamped.x() * 4;
                                        frame = QImage(ptr, clamped.width(), clamped.height(),
                                                       full_mon.bytesPerLine(), QImage::Format_RGB32);
                                    }
                                } else {
                                    if (access_lost) dxgi_dupl.release();
                                    frame = stream_capture_window_image(window_handle, lost, minimized, &capture_surface);
                                }
                            }
                        }
                    }
                }

                if (lost) {
                    active.store(false);
                    QString reason = (source_type == STREAM_SOURCE_WINDOW)
                        ? "The shared application window was closed. Stream stopped."
                        : "The shared display was disconnected. Stream stopped.";
                    QCoreApplication *app = QCoreApplication::instance();
                    if (app) {
                        QMetaObject::invokeMethod(app, [reason]() {
                            stream_stop_local(true);
                            if (on_stream_error) on_stream_error(reason);
                        }, Qt::QueuedConnection);
                    }
                    return;
                }

                if (gpu_nv12_ready) {
                    encode_prepared_yuv_frame_on_thread(true);
                } else if (!frame.isNull()) {
                    if (source_type == STREAM_SOURCE_WINDOW && (last_valid_frame.isNull() || now_ms - last_valid_save_ms >= 250)) {
                        last_valid_frame = frame.copy();
                        last_valid_save_ms = now_ms;
                    }
                    encode_and_send_on_thread(frame);
                } else if (minimized) {
                    // Window minimized: hold last frame cleanly (send on keyframe request or at 2 FPS)
                    if (force_keyframe.load() || (now_ms - last_minimized_hold_ms >= 500)) {
                        last_minimized_hold_ms = now_ms;
                        if (has_nv12_frame) {
                            encode_prepared_yuv_frame_on_thread(true);
                        } else if (!last_valid_frame.isNull()) {
                            encode_and_send_on_thread(last_valid_frame);
                        }
                    }
                }
            });
            worker_capture_timer->start(interval_ms);
        }
#endif
        return true;
    }

    void encode_prepared_yuv_frame_on_thread(bool emit_preview_from_yuv = false) {
        if (!active.load() || !codec_ctx || !yuv_frame || !pkt) {
            busy.store(false);
            return;
        }

        if (emit_preview_from_yuv && self_preview_active.load() && on_stream_frame_ready) {
            uint64_t uid = local_user_id.load();
            if (uid > 0) {
                if (!preview_sws_ctx) {
                    preview_sws_ctx = sws_getContext(
                        enc_w, enc_h, static_cast<AVPixelFormat>(yuv_frame->format),
                        enc_w, enc_h, AV_PIX_FMT_BGRA,
                        SWS_POINT, nullptr, nullptr, nullptr);
                }
                if (preview_sws_ctx) {
                    QImage preview_img(enc_w, enc_h, QImage::Format_RGB32);
                    uint8_t *dst_slices[1] = { preview_img.bits() };
                    int dst_stride[1] = { static_cast<int>(preview_img.bytesPerLine()) };
                    sws_scale(preview_sws_ctx, yuv_frame->data, yuv_frame->linesize, 0, enc_h, dst_slices, dst_stride);
                    QCoreApplication *app = QCoreApplication::instance();
                    if (app) {
                        QMetaObject::invokeMethod(app, [uid, preview_img]() {
                            if (on_stream_frame_ready) {
                                on_stream_frame_ready(uid, preview_img);
                            }
                        }, Qt::QueuedConnection);
                    }
                }
            }
        }

        yuv_frame->pts = pts++;
        if (force_keyframe.exchange(false)) {
            yuv_frame->pict_type = AV_PICTURE_TYPE_I;
            yuv_frame->flags |= AV_FRAME_FLAG_KEY;
        } else {
            yuv_frame->pict_type = AV_PICTURE_TYPE_NONE;
            yuv_frame->flags &= ~AV_FRAME_FLAG_KEY;
        }

        auto scan_and_cache_h264_nals = [this](const uint8_t *buf, int len, bool &has_sps, bool &has_pps, bool &has_idr) {
            has_sps = false;
            has_pps = false;
            has_idr = false;
            QByteArray found_sps_pps;
            int i = 0;
            while (i + 3 < len) {
                int sc_len = 0;
                if (buf[i] == 0x00 && buf[i + 1] == 0x00) {
                    if (buf[i + 2] == 0x01) {
                        sc_len = 3;
                    } else if (i + 3 < len && buf[i + 2] == 0x00 && buf[i + 3] == 0x01) {
                        sc_len = 4;
                    }
                }
                if (sc_len == 0) {
                    ++i;
                    continue;
                }
                int nal_start = i + sc_len;
                if (nal_start >= len) break;
                // Find next start code to determine this NAL unit's end
                int next_sc = len;
                for (int j = nal_start + 1; j + 2 < len; ++j) {
                    if (buf[j] == 0x00 && buf[j + 1] == 0x00 &&
                        (buf[j + 2] == 0x01 || (j + 3 < len && buf[j + 2] == 0x00 && buf[j + 3] == 0x01))) {
                        next_sc = j;
                        break;
                    }
                }
                uint8_t nal_type = buf[nal_start] & 0x1F;
                if (nal_type == 7) {
                    has_sps = true;
                    found_sps_pps.append(reinterpret_cast<const char*>(buf + i), next_sc - i);
                } else if (nal_type == 8) {
                    has_pps = true;
                    found_sps_pps.append(reinterpret_cast<const char*>(buf + i), next_sc - i);
                } else if (nal_type == 5) {
                    has_idr = true;
                }
                i = next_sc;
            }
            if (has_sps && has_pps && !found_sps_pps.isEmpty()) {
                cached_sps_pps = found_sps_pps;
            }
        };

        if (avcodec_send_frame(codec_ctx, yuv_frame) >= 0) {
            while (avcodec_receive_packet(codec_ctx, pkt) == 0) {
                if (pkt->size > 0 && pkt->data) {
                    bool is_kf = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
                    bool has_sps = false;
                    bool has_pps = false;
                    bool has_idr = false;
                    if (codec_id == STREAM_CODEC_H264) {
                        scan_and_cache_h264_nals(pkt->data, pkt->size, has_sps, has_pps, has_idr);
                        if (has_idr || has_sps) is_kf = true;
                    }

                    uint8_t flags = 0;
                    if (is_kf) {
                        flags |= STREAM_FLAG_KEYFRAME;
                    }

                    // Guarantee SPS/PPS headers are inline on every keyframe (critical for AMD AMF / NVENC / QSV)
                    QByteArray with_headers;
                    const char *raw_data = reinterpret_cast<const char*>(pkt->data);
                    int total_len = pkt->size;
                    if (codec_id == STREAM_CODEC_H264 && is_kf && (!has_sps || !has_pps)) {
                        if (!cached_sps_pps.isEmpty()) {
                            with_headers.reserve(cached_sps_pps.size() + pkt->size);
                            with_headers.append(cached_sps_pps);
                            with_headers.append(raw_data, total_len);
                            raw_data = with_headers.constData();
                            total_len = with_headers.size();
                        } else if (codec_ctx->extradata && codec_ctx->extradata_size > 0) {
                            with_headers.reserve(codec_ctx->extradata_size + pkt->size);
                            with_headers.append(reinterpret_cast<const char*>(codec_ctx->extradata), codec_ctx->extradata_size);
                            with_headers.append(raw_data, total_len);
                            raw_data = with_headers.constData();
                            total_len = with_headers.size();
                        }
                    }
                    uint32_t fid = ++frame_id;
                    int chunk_count = (total_len + STREAM_CHUNK_DATA_MAX - 1) / STREAM_CHUNK_DATA_MAX;
                    if (chunk_count > 0 && chunk_count <= 2048) {
                        QVector<QByteArray> batch;
                        batch.reserve(chunk_count);
                        for (int ci = 0; ci < chunk_count; ++ci) {
                            int offset = ci * STREAM_CHUNK_DATA_MAX;
                            int clen = qMin(STREAM_CHUNK_DATA_MAX, total_len - offset);

                            stream_chunk_header_t chdr;
                            chdr.frame_id = fid;
                            chdr.chunk_index = static_cast<uint16_t>(ci);
                            chdr.chunk_count = static_cast<uint16_t>(chunk_count);
                            chdr.width = static_cast<uint16_t>(enc_w);
                            chdr.height = static_cast<uint16_t>(enc_h);
                            chdr.codec_id = codec_id;
                            chdr.flags = flags;
                            chdr.source_type = source_type;
                            chdr.reserved = 0;

                            QByteArray udp_payload;
                            udp_payload.reserve(static_cast<int>(sizeof(stream_chunk_header_t)) + clen);
                            udp_payload.append(reinterpret_cast<const char*>(&chdr), sizeof(chdr));
                            udp_payload.append(raw_data + offset, clen);
                            batch.append(std::move(udp_payload));
                        }
                        voice_send_stream_batch(STREAM_VIDEO_DATA, batch);

                        qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
                        if (tx_stats_start_ms == 0) {
                            tx_stats_start_ms = now_ms;
                            tx_stats_bytes = 0;
                            tx_stats_frames = 0;
                        }
                        tx_stats_bytes += static_cast<uint64_t>(total_len) +
                            static_cast<uint64_t>(chunk_count) * (sizeof(voice_packet_header_t) + sizeof(stream_chunk_header_t));
                        tx_stats_frames++;
                        qint64 elapsed_ms = now_ms - tx_stats_start_ms;
                        if (elapsed_ms >= 1000) {
                            stream_local_stats_t st;
                            st.rx_bitrate_kbps = static_cast<uint32_t>((tx_stats_bytes * 8ULL) / static_cast<uint64_t>(elapsed_ms));
                            st.rx_fps = static_cast<uint32_t>((static_cast<uint64_t>(tx_stats_frames) * 1000ULL) / static_cast<uint64_t>(elapsed_ms));
                            tx_stats_bytes = 0;
                            tx_stats_frames = 0;
                            tx_stats_start_ms = now_ms;
                            if (self_preview_active.load() && on_stream_local_stats) {
                                uint64_t uid = local_user_id.load();
                                QCoreApplication *app = QCoreApplication::instance();
                                if (app && uid > 0) {
                                    QMetaObject::invokeMethod(app, [uid, st]() {
                                        if (on_stream_local_stats) on_stream_local_stats(uid, st);
                                    }, Qt::QueuedConnection);
                                }
                            }
                        }
                    }
                }
                av_packet_unref(pkt);
            }
        }
        busy.store(false);
    }

    void encode_and_send_on_thread(const QImage &raw_img) {
        if (!active.load() || !codec_ctx || !yuv_frame || !pkt || raw_img.isNull()) {
            busy.store(false);
            return;
        }

        QImage bgra = (raw_img.format() == QImage::Format_RGB32 || raw_img.format() == QImage::Format_ARGB32)
            ? raw_img
            : raw_img.convertToFormat(QImage::Format_RGB32);

        if (self_preview_active.load() && on_stream_frame_ready) {
            uint64_t uid = local_user_id.load();
            QImage preview_copy = bgra.copy();
            QCoreApplication *app = QCoreApplication::instance();
            if (app && uid > 0) {
                QMetaObject::invokeMethod(app, [uid, preview_copy]() {
                    if (on_stream_frame_ready) {
                        on_stream_frame_ready(uid, preview_copy);
                    }
                }, Qt::QueuedConnection);
            }
        }

        // Preserve aspect ratio on CPU fallback path if aspect ratio differs from enc_w x enc_h
        double src_ar = static_cast<double>(bgra.width()) / qMax(1, bgra.height());
        double dst_ar = static_cast<double>(enc_w) / qMax(1, enc_h);
        if (qAbs(src_ar - dst_ar) > 0.02) {
            QImage canvas(enc_w, enc_h, QImage::Format_RGB32);
            canvas.fill(Qt::black);
            QImage scaled = bgra.scaled(enc_w, enc_h, Qt::KeepAspectRatio, Qt::FastTransformation);
            int ox = (enc_w - scaled.width()) / 2;
            int oy = (enc_h - scaled.height()) / 2;
            for (int y = 0; y < scaled.height(); ++y) {
                std::memcpy(canvas.scanLine(oy + y) + ox * 4,
                            scaled.constScanLine(y),
                            static_cast<size_t>(scaled.width()) * 4);
            }
            bgra = std::move(canvas);
        }

        if (!sws_ctx || src_w != bgra.width() || src_h != bgra.height()) {
            if (sws_ctx) sws_freeContext(sws_ctx);
            src_w = bgra.width();
            src_h = bgra.height();
            sws_ctx = sws_getContext(
                src_w, src_h, AV_PIX_FMT_BGRA,
                enc_w, enc_h, codec_ctx->pix_fmt,
                sws_flags, nullptr, nullptr, nullptr);
        }

        if (!sws_ctx) {
            busy.store(false);
            return;
        }

        av_frame_make_writable(yuv_frame);
        const uint8_t *src_slices[1] = { bgra.constBits() };
        int src_stride[1] = { static_cast<int>(bgra.bytesPerLine()) };
        sws_scale(sws_ctx, src_slices, src_stride, 0, src_h, yuv_frame->data, yuv_frame->linesize);

        encode_prepared_yuv_frame_on_thread(false);
    }

    void submit_frame(const QImage &img) {
        if (!active.load() || img.isNull()) return;
        if (busy.exchange(true)) return;
        QMetaObject::invokeMethod(context, [this, img]() {
            encode_and_send_on_thread(img);
        }, Qt::QueuedConnection);
    }

    void stop() {
        active.store(false);
        if (thread.isRunning() && context) {
            QMetaObject::invokeMethod(context, [this]() {
                close_codec_on_thread();
            }, Qt::BlockingQueuedConnection);
        }
        busy.store(false);
    }

    void shutdown() {
        stop();
        if (thread.isRunning()) {
            thread.quit();
            thread.wait();
        }
        context = nullptr;
    }
};

// ============================================================================
// FFmpeg Decoder Worker (Dedicated Thread)
// ============================================================================

struct stream_reassembly_frame_t {
    uint16_t chunk_count = 0;
    uint16_t received_count = 0;
    uint8_t codec_id = 0;
    uint8_t flags = 0;
    qint64 first_seen_ms = 0;
    QVector<QByteArray> chunks;
};

struct stream_decoder_engine_t {
    QThread thread;
    QObject *context = nullptr;
    AVCodecContext *codec_ctx = nullptr;
    SwsContext *sws_ctx = nullptr;
    AVFrame *dec_frame = nullptr;
    AVPacket *pkt = nullptr;
    int sws_w = 0;
    int sws_h = 0;
    int sws_fmt = -1;
    uint8_t active_codec_id = 0xFF;

    QMutex watch_mutex;
    uint64_t watching_streamer_id = 0;
    std::atomic<uint64_t> watch_generation{0};
    QMutex incoming_mutex;
    QQueue<QPair<uint64_t, QByteArray>> incoming_chunks;
    bool drain_scheduled = false;

    uint32_t last_decoded_frame_id = 0;
    bool has_keyframe = false;
    qint64 last_kf_req_ms = 0;
    QMap<uint32_t, stream_reassembly_frame_t> pending_frames;

    qint64 stats_window_start_ms = 0;
    uint64_t stats_bytes = 0;
    uint32_t stats_frames = 0;

    // Lightweight diagnostics while waiting for first decoded frame
    qint64 last_diag_ms = 0;
    uint32_t diag_chunks_rx = 0;
    uint32_t diag_frames_complete = 0;
    uint32_t diag_kf_complete = 0;
    uint32_t diag_kf_incomplete = 0;
    int diag_last_send_ret = 0;

    stream_decoder_engine_t() {
        thread.setObjectName("StreamDecoder");
        context = new QObject();
        context->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
        thread.start();
    }

    ~stream_decoder_engine_t() {
        shutdown();
    }

    void close_decoder_on_thread() {
        if (sws_ctx) { sws_freeContext(sws_ctx); sws_ctx = nullptr; }
        if (dec_frame) { av_frame_free(&dec_frame); dec_frame = nullptr; }
        if (pkt) { av_packet_free(&pkt); pkt = nullptr; }
        if (codec_ctx) { avcodec_free_context(&codec_ctx); codec_ctx = nullptr; }
        sws_w = 0;
        sws_h = 0;
        sws_fmt = -1;
        active_codec_id = 0xFF;
        pending_frames.clear();
        last_decoded_frame_id = 0;
        has_keyframe = false;
        last_kf_req_ms = 0;
        last_diag_ms = 0;
        diag_chunks_rx = 0;
        diag_frames_complete = 0;
        diag_kf_complete = 0;
        diag_kf_incomplete = 0;
        diag_last_send_ret = 0;
    }

    void request_keyframe_if_needed_on_thread(uint64_t streamer_id, qint64 now_ms) {
        if (streamer_id == 0 || (now_ms - last_kf_req_ms) < 800) return;
        last_kf_req_ms = now_ms;
        QByteArray req_payload(reinterpret_cast<const char*>(&streamer_id), sizeof(streamer_id));
        voice_send_stream_packet(STREAM_KEYFRAME_REQ, req_payload);
    }

    bool ensure_decoder_on_thread(uint8_t codec_id) {
        if (codec_ctx && active_codec_id == codec_id) return true;
        close_decoder_on_thread();

        AVCodecID av_id = (codec_id == STREAM_CODEC_MPEG4) ? AV_CODEC_ID_MPEG4 : AV_CODEC_ID_H264;
        const AVCodec *codec = avcodec_find_decoder(av_id);
        if (!codec) return false;

        codec_ctx = avcodec_alloc_context3(codec);
        if (!codec_ctx) return false;
        codec_ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;

        if (avcodec_open2(codec_ctx, codec, nullptr) < 0) {
            avcodec_free_context(&codec_ctx);
            return false;
        }
        dec_frame = av_frame_alloc();
        pkt = av_packet_alloc();
        active_codec_id = codec_id;
        return true;
    }

    void decode_complete_frame_on_thread(uint64_t streamer_id, uint8_t codec_id, uint8_t flags, const QByteArray &raw_payload) {
        QByteArray bitstream = raw_payload;
        if (flags & STREAM_FLAG_ZLIB) {
            bitstream = stream_zlib_decompress(raw_payload);
            if (bitstream.isEmpty()) return;
        }

        bool is_kf = (flags & STREAM_FLAG_KEYFRAME) != 0;
        if (!has_keyframe && !is_kf && codec_id == STREAM_CODEC_H264) {
            const uint8_t *b = reinterpret_cast<const uint8_t*>(bitstream.constData());
            int blen = bitstream.size();
            for (int i = 0; i + 4 < blen; ++i) {
                if (b[i] == 0x00 && b[i + 1] == 0x00) {
                    int np = (b[i + 2] == 0x01) ? (i + 3) : ((b[i + 2] == 0x00 && b[i + 3] == 0x01) ? (i + 4) : -1);
                    if (np > 0 && np < blen) {
                        uint8_t nt = b[np] & 0x1F;
                        if (nt == 7 || nt == 5) {
                            is_kf = true;
                            break;
                        }
                        i = np;
                    }
                }
            }
        }
        if (!has_keyframe && !is_kf) {
            request_keyframe_if_needed_on_thread(streamer_id, QDateTime::currentMSecsSinceEpoch());
            return;
        }
        if (!ensure_decoder_on_thread(codec_id)) return;

        av_packet_unref(pkt);
        if (av_new_packet(pkt, bitstream.size()) < 0) return;
        std::memcpy(pkt->data, bitstream.constData(), static_cast<size_t>(bitstream.size()));

        uint64_t gen = watch_generation.load();
        int send_ret = avcodec_send_packet(codec_ctx, pkt);
        diag_last_send_ret = send_ret;
        if (send_ret == 0) {
            while (avcodec_receive_frame(codec_ctx, dec_frame) == 0) {
                has_keyframe = true;
                int w = dec_frame->width;
                int h = dec_frame->height;
                if (w <= 0 || h <= 0) continue;

                if (!sws_ctx || sws_w != w || sws_h != h || sws_fmt != dec_frame->format) {
                    if (sws_ctx) sws_freeContext(sws_ctx);
                    sws_w = w;
                    sws_h = h;
                    sws_fmt = dec_frame->format;
                    sws_ctx = sws_getContext(
                        w, h, static_cast<AVPixelFormat>(dec_frame->format),
                        w, h, AV_PIX_FMT_BGRA,
                        SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                }
                if (!sws_ctx) continue;

                QImage out_img(w, h, QImage::Format_RGB32);
                uint8_t *dst_slices[1] = { out_img.bits() };
                int dst_stride[1] = { static_cast<int>(out_img.bytesPerLine()) };
                sws_scale(sws_ctx, dec_frame->data, dec_frame->linesize, 0, h, dst_slices, dst_stride);

                stats_frames++;

                if (on_stream_frame_ready) {
                    QCoreApplication *app = QCoreApplication::instance();
                    if (app) {
                        QMetaObject::invokeMethod(app, [this, streamer_id, out_img, gen]() {
                            if (gen == watch_generation.load() && on_stream_frame_ready) {
                                on_stream_frame_ready(streamer_id, out_img);
                            }
                        }, Qt::QueuedConnection);
                    }
                }
            }
        } else if (!has_keyframe) {
            request_keyframe_if_needed_on_thread(streamer_id, QDateTime::currentMSecsSinceEpoch());
        }
        av_packet_unref(pkt);
    }

    void handle_chunk_on_thread(uint64_t streamer_id, const QByteArray &payload) {
        uint64_t target = 0;
        {
            QMutexLocker lk(&watch_mutex);
            target = watching_streamer_id;
        }
        if (target == 0 || target != streamer_id) return;
        if (payload.size() <= static_cast<int>(sizeof(stream_chunk_header_t))) return;

        stream_chunk_header_t chdr;
        std::memcpy(&chdr, payload.constData(), sizeof(chdr));
        if (chdr.chunk_count == 0 || chdr.chunk_count > 2048 || chdr.chunk_index >= chdr.chunk_count) return;

        diag_chunks_rx++;

        qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
        if (stats_window_start_ms == 0) {
            stats_window_start_ms = now_ms;
            stats_bytes = 0;
            stats_frames = 0;
        }
        stats_bytes += static_cast<uint64_t>(payload.size() + sizeof(voice_packet_header_t));
        qint64 elapsed_ms = now_ms - stats_window_start_ms;
        if (elapsed_ms >= 1000) {
            stream_local_stats_t st;
            st.rx_bitrate_kbps = static_cast<uint32_t>((stats_bytes * 8ULL) / static_cast<uint64_t>(elapsed_ms));
            st.rx_fps = static_cast<uint32_t>((static_cast<uint64_t>(stats_frames) * 1000ULL) / static_cast<uint64_t>(elapsed_ms));
            stats_bytes = 0;
            stats_frames = 0;
            stats_window_start_ms = now_ms;
            if (on_stream_local_stats) {
                QCoreApplication *app = QCoreApplication::instance();
                if (app) {
                    QMetaObject::invokeMethod(app, [streamer_id, st]() {
                        if (on_stream_local_stats) on_stream_local_stats(streamer_id, st);
                    }, Qt::QueuedConnection);
                }
            }
        }

        if (!has_keyframe && (last_diag_ms == 0 || now_ms - last_diag_ms >= 2000)) {
            if (last_diag_ms != 0) {
                qWarning() << "[StreamDecoder] Waiting for first frame:"
                           << "chunks_rx=" << diag_chunks_rx
                           << "frames_complete=" << diag_frames_complete
                           << "kf_complete=" << diag_kf_complete
                           << "kf_incomplete_dropped=" << diag_kf_incomplete
                           << "pending=" << pending_frames.size()
                           << "last_send_ret=" << diag_last_send_ret;
            }
            last_diag_ms = now_ms;
        }

        if (has_keyframe && last_decoded_frame_id > 0 && chdr.frame_id <= last_decoded_frame_id &&
            (last_decoded_frame_id - chdr.frame_id) < 100000) {
            return;
        }

        for (auto it = pending_frames.begin(); it != pending_frames.end(); ) {
            bool is_kf_entry = (it.value().flags & STREAM_FLAG_KEYFRAME) != 0;
            qint64 timeout_ms = is_kf_entry ? 1000 : 500;
            if (now_ms - it.value().first_seen_ms > timeout_ms) {
                if (is_kf_entry) {
                    diag_kf_incomplete++;
                    request_keyframe_if_needed_on_thread(streamer_id, now_ms);
                }
                it = pending_frames.erase(it);
            } else {
                ++it;
            }
        }

        // While waiting for the first keyframe, skip buffering non-keyframe P-frames
        // so they don't bloat pending_frames or evict an in-flight keyframe.
        if (!has_keyframe && (chdr.flags & STREAM_FLAG_KEYFRAME) == 0) {
            request_keyframe_if_needed_on_thread(streamer_id, now_ms);
            return;
        }

        auto &entry = pending_frames[chdr.frame_id];
        if (entry.chunk_count == 0) {
            entry.chunk_count = chdr.chunk_count;
            entry.codec_id = chdr.codec_id;
            entry.flags = chdr.flags;
            entry.first_seen_ms = now_ms;
            entry.chunks.resize(chdr.chunk_count);
        }
        if (entry.chunk_count != chdr.chunk_count) return;

        if (entry.chunks[chdr.chunk_index].isEmpty()) {
            entry.chunks[chdr.chunk_index] = payload.mid(sizeof(stream_chunk_header_t));
            entry.received_count++;
        }

        if (entry.received_count == entry.chunk_count) {
            QByteArray full;
            int total = 0;
            for (const QByteArray &c : entry.chunks) total += c.size();
            full.reserve(total);
            for (const QByteArray &c : entry.chunks) full.append(c);

            uint8_t c_id = entry.codec_id;
            uint8_t fl = entry.flags;
            uint32_t fid = chdr.frame_id;
            pending_frames.remove(fid);

            diag_frames_complete++;
            if (fl & STREAM_FLAG_KEYFRAME) diag_kf_complete++;

            decode_complete_frame_on_thread(streamer_id, c_id, fl, full);

            // Only advance last_decoded_frame_id & purge older pending frames
            // once we actually have a decoded keyframe!
            if (has_keyframe) {
                last_decoded_frame_id = fid;
                for (auto it = pending_frames.begin(); it != pending_frames.end(); ) {
                    if (it.key() < fid && (fid - it.key()) < 100000) {
                        it = pending_frames.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }
    }

    void drain_incoming_on_thread() {
        QQueue<QPair<uint64_t, QByteArray>> batch;
        {
            QMutexLocker lk(&incoming_mutex);
            batch.swap(incoming_chunks);
            drain_scheduled = false;
        }
        while (!batch.isEmpty()) {
            auto item = batch.dequeue();
            handle_chunk_on_thread(item.first, item.second);
        }
    }

    void set_watching(uint64_t streamer_id) {
        ++watch_generation;
        {
            QMutexLocker lk(&watch_mutex);
            watching_streamer_id = streamer_id;
        }
        {
            QMutexLocker lk(&incoming_mutex);
            incoming_chunks.clear();
        }
        if (!context || !thread.isRunning()) return;
        QMetaObject::invokeMethod(context, [this]() {
            close_decoder_on_thread();
            stats_window_start_ms = 0;
            stats_bytes = 0;
            stats_frames = 0;
        }, Qt::QueuedConnection);
    }

    void push_datagram(uint64_t streamer_id, const QByteArray &payload) {
        {
            QMutexLocker lk(&watch_mutex);
            if (watching_streamer_id == 0 || watching_streamer_id != streamer_id) return;
        }
        bool should_schedule = false;
        {
            QMutexLocker lk(&incoming_mutex);
            if (incoming_chunks.size() > 4096) {
                incoming_chunks.dequeue();
            }
            incoming_chunks.enqueue(qMakePair(streamer_id, payload));
            if (!drain_scheduled) {
                drain_scheduled = true;
                should_schedule = true;
            }
        }
        if (should_schedule && context && thread.isRunning()) {
            QMetaObject::invokeMethod(context, [this]() {
                drain_incoming_on_thread();
            }, Qt::QueuedConnection);
        }
    }

    void shutdown() {
        if (!thread.isRunning() || !context) return;
        set_watching(0);
        QMetaObject::invokeMethod(context, [this]() {
            close_decoder_on_thread();
        }, Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
        context = nullptr;
    }
};

// ============================================================================
// Client Stream Controller (GUI Thread)
// ============================================================================

struct client_stream_manager_t {
    bool is_streaming = false;
    stream_start_config_t config;
    uint64_t watching_streamer_id = 0;

    QTimer *fallback_capture_timer = nullptr;
#ifdef Q_OS_LINUX
    WaylandPortalCapturer *wayland_capturer = nullptr;
#endif
    QCamera *camera = nullptr;
    QMediaCaptureSession *camera_session = nullptr;
    QVideoSink *camera_sink = nullptr;
    QMediaDevices *video_devices_watcher = nullptr;
    qint64 last_cam_frame_ms = 0;

    stream_encoder_engine_t encoder;
    stream_decoder_engine_t decoder;
    StreamAudioCaptureThread audio_capturer;
    stream_audio_player_t audio_player;
};

inline client_stream_manager_t& stream_manager() {
    static client_stream_manager_t mgr;
    return mgr;
}

inline bool stream_is_active() {
    return stream_manager().is_streaming;
}

inline uint64_t stream_watching_id() {
    return stream_manager().watching_streamer_id;
}

inline void stream_stop_local(bool notify_server) {
    auto &mgr = stream_manager();
    bool was_streaming = mgr.is_streaming;
    if (!was_streaming && !mgr.fallback_capture_timer && !mgr.camera &&
        !mgr.video_devices_watcher && !mgr.encoder.active.load()
#ifdef Q_OS_LINUX
        && !mgr.wayland_capturer
#endif
    ) {
        return;
    }
    mgr.is_streaming = false;

    if (mgr.fallback_capture_timer) {
        mgr.fallback_capture_timer->stop();
        mgr.fallback_capture_timer->deleteLater();
        mgr.fallback_capture_timer = nullptr;
    }
#ifdef Q_OS_LINUX
    if (mgr.wayland_capturer) {
        mgr.wayland_capturer->stop();
        mgr.wayland_capturer->deleteLater();
        mgr.wayland_capturer = nullptr;
    }
#endif
    if (mgr.video_devices_watcher) {
        mgr.video_devices_watcher->disconnect();
        mgr.video_devices_watcher->deleteLater();
        mgr.video_devices_watcher = nullptr;
    }
    if (mgr.camera) {
        mgr.camera->disconnect();
        mgr.camera->stop();
        mgr.camera->deleteLater();
        mgr.camera = nullptr;
    }
    if (mgr.camera_session) {
        mgr.camera_session->deleteLater();
        mgr.camera_session = nullptr;
    }
    if (mgr.camera_sink) {
        mgr.camera_sink->disconnect();
        mgr.camera_sink->deleteLater();
        mgr.camera_sink = nullptr;
    }

    mgr.audio_capturer.stop_capture();
    mgr.encoder.stop();

    if (was_streaming && notify_server) {
        user_send_stream_state(false, 0, 0, 0, 0, 0, "");
    }
    if (was_streaming && on_local_stream_state_changed) {
        on_local_stream_state_changed(false, "");
    }
}

inline bool stream_start_local(const stream_start_config_t &cfg) {
    if (voice_ui_state.current_room_id == 0) {
        if (on_stream_error) on_stream_error("Please join a voice room before streaming.");
        return false;
    }

    stream_stop_local(true);

    auto &mgr = stream_manager();
    mgr.config = cfg;

    // Validate selected device BEFORE opening encoder
    if (cfg.source_type == STREAM_SOURCE_WINDOW) {
#ifdef Q_OS_WIN
        HWND hwnd = reinterpret_cast<HWND>(cfg.window_handle);
        if (!hwnd || !IsWindow(hwnd)) {
            if (on_stream_error) on_stream_error("Selected application window is no longer available.");
            return false;
        }
#endif
    } else if (cfg.source_type == STREAM_SOURCE_SCREEN) {
        if (!cfg.screen_phys_rect.isValid()) {
            const auto screens = stream_enumerate_screens();
            if (screens.isEmpty()) {
                if (on_stream_error) on_stream_error("No display available to stream.");
                return false;
            }
            mgr.config.screen_phys_rect = screens[0].screen_phys_rect;
        }
    } else if (cfg.source_type == STREAM_SOURCE_CAMERA) {
        bool cam_exists = false;
        for (const QCameraDevice &c : QMediaDevices::videoInputs()) {
            if (c.id() == cfg.camera_id) {
                cam_exists = true;
                break;
            }
        }
        if (!cam_exists && QMediaDevices::defaultVideoInput().isNull()) {
            if (on_stream_error) on_stream_error("Selected camera is not connected.");
            return false;
        }
    }

    int enc_w = (mgr.config.target_width / 2) * 2;
    int enc_h = (mgr.config.target_height / 2) * 2;
    if (enc_w < 320) enc_w = 1280;
    if (enc_h < 240) enc_h = 720;
    int fps = qBound(5, mgr.config.fps, 60);
    int kbps = qBound(300, mgr.config.bitrate_kbps, 10000);
    mgr.config.target_width = enc_w;
    mgr.config.target_height = enc_h;
    mgr.config.fps = fps;
    mgr.config.bitrate_kbps = kbps;

    mgr.encoder.local_user_id.store(client.user_id);
    mgr.encoder.active.store(true);
    bool opened = false;
    QString err;
    QMetaObject::invokeMethod(mgr.encoder.context, [&mgr, &opened, &err]() {
        opened = mgr.encoder.open_codec_on_thread(mgr.config, err);
    }, Qt::BlockingQueuedConnection);

    if (!opened) {
        mgr.encoder.active.store(false);
        if (on_stream_error) on_stream_error(err.isEmpty() ? "Failed to initialize FFmpeg encoder." : err);
        return false;
    }

    mgr.is_streaming = true;

    if (mgr.config.source_type == STREAM_SOURCE_CAMERA) {
        QCameraDevice chosen;
        for (const QCameraDevice &c : QMediaDevices::videoInputs()) {
            if (c.id() == mgr.config.camera_id) {
                chosen = c;
                break;
            }
        }
        if (chosen.isNull()) {
            chosen = QMediaDevices::defaultVideoInput();
        }
        if (chosen.isNull()) {
            stream_stop_local(false);
            if (on_stream_error) on_stream_error("No camera device available.");
            return false;
        }

        QByteArray active_cam_id = chosen.id();
        mgr.camera = new QCamera(chosen);
        mgr.camera_session = new QMediaCaptureSession();
        mgr.camera_sink = new QVideoSink();
        mgr.camera_session->setCamera(mgr.camera);
        mgr.camera_session->setVideoSink(mgr.camera_sink);
        mgr.last_cam_frame_ms = 0;

        // Safe hot-unplug / error handling for camera
        QObject::connect(mgr.camera, &QCamera::errorOccurred, mgr.camera,
                         [](QCamera::Error err_code, const QString &err_str) {
            if (err_code != QCamera::NoError) {
                QString msg = err_str.isEmpty() ? "Camera error or disconnected. Stream stopped."
                                                : ("Camera error: " + err_str);
                QMetaObject::invokeMethod(QCoreApplication::instance(), [msg]() {
                    if (stream_is_active()) {
                        stream_stop_local(true);
                        if (on_stream_error) on_stream_error(msg);
                    }
                }, Qt::QueuedConnection);
            }
        });

        mgr.video_devices_watcher = new QMediaDevices();
        QObject::connect(mgr.video_devices_watcher, &QMediaDevices::videoInputsChanged,
                         mgr.video_devices_watcher, [active_cam_id]() {
            if (!stream_is_active()) return;
            bool still_present = false;
            for (const QCameraDevice &c : QMediaDevices::videoInputs()) {
                if (c.id() == active_cam_id) {
                    still_present = true;
                    break;
                }
            }
            if (!still_present) {
                stream_stop_local(true);
                if (on_stream_error) on_stream_error("Camera was disconnected. Stream stopped.");
            }
        });

        int min_interval_ms = qMax(14, 1000 / fps);
        QObject::connect(mgr.camera_sink, &QVideoSink::videoFrameChanged,
                         mgr.camera_sink, [&mgr, min_interval_ms](const QVideoFrame &frame) {
            if (!mgr.is_streaming || !frame.isValid()) return;
            qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (now - mgr.last_cam_frame_ms < min_interval_ms) return;
            mgr.last_cam_frame_ms = now;
            QImage img = frame.toImage();
            if (!img.isNull()) {
                mgr.encoder.submit_frame(img);
            }
        });
        mgr.camera->start();
    } else {
#ifdef Q_OS_LINUX
        if (linux_is_wayland()) {
            mgr.wayland_capturer = new WaylandPortalCapturer();
            mgr.wayland_capturer->on_frame = [&mgr](const QImage &img) {
                if (mgr.is_streaming && !img.isNull()) {
                    mgr.encoder.submit_frame(img);
                }
            };
            mgr.wayland_capturer->on_error = [](const QString &msg) {
                if (stream_is_active()) {
                    stream_stop_local(true);
                    if (on_stream_error) on_stream_error(msg);
                }
            };
            QString portal_err;
            bool is_win = (mgr.config.source_type == STREAM_SOURCE_WINDOW);
            if (!mgr.wayland_capturer->start(is_win, enc_w, enc_h, fps, portal_err)) {
                stream_stop_local(false);
                if (on_stream_error) on_stream_error(portal_err);
                return false;
            }
        } else {
            // X11 capture via QScreen::grabWindow (supports both Screen and Application Window)
            mgr.fallback_capture_timer = new QTimer();
            mgr.fallback_capture_timer->setTimerType(Qt::PreciseTimer);
            int interval_ms = qMax(16, 1000 / fps);
            QObject::connect(mgr.fallback_capture_timer, &QTimer::timeout, [&mgr]() {
                if (!mgr.is_streaming) return;
                if (mgr.config.source_type == STREAM_SOURCE_WINDOW && mgr.config.window_handle != 0) {
                    QScreen *prim = QGuiApplication::primaryScreen();
                    if (!prim) return;
                    QPixmap px = prim->grabWindow(static_cast<WId>(mgr.config.window_handle));
                    if (!px.isNull()) mgr.encoder.submit_frame(px.toImage());
                } else {
                    const QList<QScreen*> screens = QGuiApplication::screens();
                    if (mgr.config.screen_index < 0 || mgr.config.screen_index >= screens.size()) {
                        stream_stop_local(true);
                        if (on_stream_error) on_stream_error("Display disconnected. Stream stopped.");
                        return;
                    }
                    QPixmap px = screens[mgr.config.screen_index]->grabWindow(0);
                    if (!px.isNull()) mgr.encoder.submit_frame(px.toImage());
                }
            });
            mgr.fallback_capture_timer->start(interval_ms);
        }
#elif !defined(Q_OS_WIN)
        // Generic non-Windows/non-Linux fallback using QScreen::grabWindow
        mgr.fallback_capture_timer = new QTimer();
        mgr.fallback_capture_timer->setTimerType(Qt::PreciseTimer);
        int interval_ms = qMax(16, 1000 / fps);
        QObject::connect(mgr.fallback_capture_timer, &QTimer::timeout, [&mgr]() {
            if (!mgr.is_streaming) return;
            const QList<QScreen*> screens = QGuiApplication::screens();
            if (mgr.config.screen_index < 0 || mgr.config.screen_index >= screens.size()) {
                stream_stop_local(true);
                if (on_stream_error) on_stream_error("Display disconnected. Stream stopped.");
                return;
            }
            QPixmap px = screens[mgr.config.screen_index]->grabWindow(0);
            if (!px.isNull()) mgr.encoder.submit_frame(px.toImage());
        });
        mgr.fallback_capture_timer->start(interval_ms);
#endif
    }

    if (mgr.config.share_audio && mgr.config.source_type != STREAM_SOURCE_CAMERA) {
        uint32_t target_pid = 0;
#ifdef Q_OS_WIN
        if (mgr.config.source_type == STREAM_SOURCE_WINDOW && mgr.config.window_handle != 0) {
            DWORD pid = 0;
            GetWindowThreadProcessId(reinterpret_cast<HWND>(mgr.config.window_handle), &pid);
            target_pid = static_cast<uint32_t>(pid);
        }
#endif
        mgr.audio_capturer.start_capture(target_pid);
    }

    user_send_stream_state(true, mgr.config.source_type, enc_w, enc_h, fps, kbps, mgr.config.title);
    if (on_local_stream_state_changed) {
        on_local_stream_state_changed(true, mgr.config.title);
    }
    return true;
}

inline void stream_start_watching(uint64_t streamer_id) {
    auto &mgr = stream_manager();
    if (mgr.watching_streamer_id > 0 && mgr.watching_streamer_id != streamer_id &&
        mgr.watching_streamer_id != client.user_id) {
        user_watch_stream(mgr.watching_streamer_id, false);
    }
    mgr.watching_streamer_id = streamer_id;

    if (streamer_id == client.user_id && mgr.is_streaming) {
        // Self-preview: render directly from local capture without duplicating UDP bandwidth or audio echo
        mgr.decoder.set_watching(0);
        mgr.audio_player.set_watching(0);
        mgr.encoder.self_preview_active.store(true);
        user_request_stream_info(streamer_id);
    } else {
        mgr.encoder.self_preview_active.store(false);
        mgr.decoder.set_watching(streamer_id);
        mgr.audio_player.set_watching(streamer_id);
        if (streamer_id > 0) {
            user_watch_stream(streamer_id, true);
            user_request_stream_info(streamer_id);
        }
    }
}

inline void stream_stop_watching(bool notify_server = true) {
    auto &mgr = stream_manager();
    uint64_t prev = mgr.watching_streamer_id;
    mgr.watching_streamer_id = 0;
    mgr.encoder.self_preview_active.store(false);
    mgr.decoder.set_watching(0);
    mgr.audio_player.set_watching(0);
    if (notify_server && prev > 0 && prev != client.user_id) {
        user_watch_stream(prev, false);
    }
}

inline void stream_set_audio_volume(int volume_pct) {
    stream_manager().audio_player.volume_pct.store(qBound(0, volume_pct, 150));
}

inline void stream_set_audio_muted(bool muted) {
    stream_manager().audio_player.muted.store(muted);
}

inline void stream_init_hooks() {
    on_stream_video_datagram = [](uint64_t streamer_id, const QByteArray &payload) {
        stream_manager().decoder.push_datagram(streamer_id, payload);
    };
    on_stream_audio_datagram = [](uint64_t streamer_id, const QByteArray &payload) {
        stream_manager().audio_player.push_packet(streamer_id, payload);
    };
    on_stream_keyframe_requested = [](uint64_t) {
        stream_manager().encoder.force_keyframe.store(true);
    };
}

inline void stream_shutdown() {
    on_stream_video_datagram = nullptr;
    on_stream_audio_datagram = nullptr;
    on_stream_keyframe_requested = nullptr;
    stream_stop_watching(false);
    stream_stop_local(false);
    auto &mgr = stream_manager();
    mgr.audio_capturer.stop_capture();
    mgr.audio_player.shutdown();
    mgr.encoder.shutdown();
    mgr.decoder.shutdown();
}

#endif // CLIENT_STREAM_H
