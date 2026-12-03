#ifndef STREAM_CAPTURE_WIN_H
#define STREAM_CAPTURE_WIN_H

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <QDebug>
#include <QImage>
#include <QRect>
#include <cstring>

extern "C" {
#include <libavutil/frame.h>
}

// ============================================================================
// GPU D3D11 VideoProcessor Scaler (BGRA -> Resized NV12 directly in VRAM!)
// Eliminates CPU sws_scale and cuts GPU->CPU transfer by ~6x at 720p!
// ============================================================================
struct d3d11_gpu_nv12_scaler_t {
    ID3D11Device *bound_device = nullptr;
    ID3D11VideoDevice *video_dev = nullptr;
    ID3D11VideoContext *video_ctx = nullptr;
    ID3D11VideoProcessorEnumerator *vp_enum = nullptr;
    ID3D11VideoProcessor *vp = nullptr;
    ID3D11Texture2D *nv12_rt = nullptr;
    ID3D11Texture2D *nv12_staging = nullptr;
    ID3D11VideoProcessorOutputView *out_view = nullptr;
    int cur_src_w = 0;
    int cur_src_h = 0;
    int cur_dst_w = 0;
    int cur_dst_h = 0;

    void release() {
        if (out_view) { out_view->Release(); out_view = nullptr; }
        if (nv12_staging) { nv12_staging->Release(); nv12_staging = nullptr; }
        if (nv12_rt) { nv12_rt->Release(); nv12_rt = nullptr; }
        if (vp) { vp->Release(); vp = nullptr; }
        if (vp_enum) { vp_enum->Release(); vp_enum = nullptr; }
        if (video_ctx) { video_ctx->Release(); video_ctx = nullptr; }
        if (video_dev) { video_dev->Release(); video_dev = nullptr; }
        bound_device = nullptr;
        cur_src_w = cur_src_h = cur_dst_w = cur_dst_h = 0;
    }

    ~d3d11_gpu_nv12_scaler_t() { release(); }

    bool ensure(ID3D11Device *dev, ID3D11DeviceContext *ctx, int src_w, int src_h, int dst_w, int dst_h) {
        if (bound_device == dev && vp && out_view && nv12_staging &&
            cur_src_w == src_w && cur_src_h == src_h &&
            cur_dst_w == dst_w && cur_dst_h == dst_h) {
            return true;
        }
        release();
        if (!dev || !ctx || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return false;

        if (FAILED(dev->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(&video_dev))) || !video_dev) {
            release();
            return false;
        }
        if (FAILED(ctx->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void**>(&video_ctx))) || !video_ctx) {
            release();
            return false;
        }

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cdesc{};
        cdesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cdesc.InputWidth = static_cast<UINT>(src_w);
        cdesc.InputHeight = static_cast<UINT>(src_h);
        cdesc.OutputWidth = static_cast<UINT>(dst_w);
        cdesc.OutputHeight = static_cast<UINT>(dst_h);
        cdesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (FAILED(video_dev->CreateVideoProcessorEnumerator(&cdesc, &vp_enum)) || !vp_enum) {
            release();
            return false;
        }
        if (FAILED(video_dev->CreateVideoProcessor(vp_enum, 0, &vp)) || !vp) {
            release();
            return false;
        }

        D3D11_TEXTURE2D_DESC rtdesc{};
        rtdesc.Width = static_cast<UINT>(dst_w);
        rtdesc.Height = static_cast<UINT>(dst_h);
        rtdesc.MipLevels = 1;
        rtdesc.ArraySize = 1;
        rtdesc.Format = DXGI_FORMAT_NV12;
        rtdesc.SampleDesc.Count = 1;
        rtdesc.Usage = D3D11_USAGE_DEFAULT;
        rtdesc.BindFlags = D3D11_BIND_RENDER_TARGET;

        if (FAILED(dev->CreateTexture2D(&rtdesc, nullptr, &nv12_rt)) || !nv12_rt) {
            release();
            return false;
        }

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovdesc{};
        ovdesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        ovdesc.Texture2D.MipSlice = 0;
        if (FAILED(video_dev->CreateVideoProcessorOutputView(nv12_rt, vp_enum, &ovdesc, &out_view)) || !out_view) {
            release();
            return false;
        }

        D3D11_TEXTURE2D_DESC sdesc = rtdesc;
        sdesc.Usage = D3D11_USAGE_STAGING;
        sdesc.BindFlags = 0;
        sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&sdesc, nullptr, &nv12_staging)) || !nv12_staging) {
            release();
            return false;
        }

        bound_device = dev;
        cur_src_w = src_w;
        cur_src_h = src_h;
        cur_dst_w = dst_w;
        cur_dst_h = dst_h;
        return true;
    }

    bool convert_to_nv12_frame(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                               ID3D11Texture2D *src_tex, int dst_w, int dst_h,
                               AVFrame *dst_frame) {
        if (!dev || !ctx || !src_tex || !dst_frame) return false;
        D3D11_TEXTURE2D_DESC sdesc{};
        src_tex->GetDesc(&sdesc);
        int sw = static_cast<int>(sdesc.Width);
        int sh = static_cast<int>(sdesc.Height);
        if (!ensure(dev, ctx, sw, sh, dst_w, dst_h)) return false;

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivdesc{};
        ivdesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivdesc.Texture2D.MipSlice = 0;
        ID3D11VideoProcessorInputView *in_view = nullptr;
        if (FAILED(video_dev->CreateVideoProcessorInputView(src_tex, vp_enum, &ivdesc, &in_view)) || !in_view) {
            return false;
        }

        RECT src_rc{ 0, 0, sw, sh };
        RECT full_dst_rc{ 0, 0, dst_w, dst_h };

        // Preserve aspect ratio (letterbox / pillarbox with black bars instead of stretching)
        double scale = qMin(static_cast<double>(dst_w) / static_cast<double>(sw),
                            static_cast<double>(dst_h) / static_cast<double>(sh));
        int fit_w = qBound(2, (static_cast<int>(sw * scale) / 2) * 2, dst_w);
        int fit_h = qBound(2, (static_cast<int>(sh * scale) / 2) * 2, dst_h);
        int off_x = ((dst_w - fit_w) / 2) & ~1;
        int off_y = ((dst_h - fit_h) / 2) & ~1;
        RECT dst_stream_rc{ off_x, off_y, off_x + fit_w, off_y + fit_h };

        D3D11_VIDEO_COLOR bg_color{};
        bg_color.RGBA.R = 0.0f;
        bg_color.RGBA.G = 0.0f;
        bg_color.RGBA.B = 0.0f;
        bg_color.RGBA.A = 1.0f;
        video_ctx->VideoProcessorSetOutputBackgroundColor(vp, FALSE, &bg_color);
        video_ctx->VideoProcessorSetStreamSourceRect(vp, 0, TRUE, &src_rc);
        video_ctx->VideoProcessorSetStreamDestRect(vp, 0, TRUE, &dst_stream_rc);
        video_ctx->VideoProcessorSetOutputTargetRect(vp, TRUE, &full_dst_rc);

        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = in_view;
        HRESULT hr = video_ctx->VideoProcessorBlt(vp, out_view, 0, 1, &stream);
        in_view->Release();
        if (FAILED(hr)) return false;

        ctx->CopyResource(nv12_staging, nv12_rt);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(nv12_staging, 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }

        av_frame_make_writable(dst_frame);
        const uint8_t *src_y = reinterpret_cast<const uint8_t*>(mapped.pData);
        const uint8_t *src_uv = src_y + static_cast<size_t>(mapped.RowPitch) * static_cast<size_t>(dst_h);

        for (int y = 0; y < dst_h; ++y) {
            std::memcpy(dst_frame->data[0] + static_cast<size_t>(y) * dst_frame->linesize[0],
                        src_y + static_cast<size_t>(y) * mapped.RowPitch,
                        static_cast<size_t>(dst_w));
        }
        int uv_h = dst_h / 2;
        for (int y = 0; y < uv_h; ++y) {
            std::memcpy(dst_frame->data[1] + static_cast<size_t>(y) * dst_frame->linesize[1],
                        src_uv + static_cast<size_t>(y) * mapped.RowPitch,
                        static_cast<size_t>(dst_w));
        }

        ctx->Unmap(nv12_staging, 0);
        return true;
    }
};

// ============================================================================
// Windows Graphics Capture (WGC) Per-Window GPU Capturer
// Captures ONLY the target window's GPU surface (no overlapping windows!)
// ============================================================================
struct wgc_window_capturer_t {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice *winrt_device = nullptr;
    ABI::Windows::Graphics::Capture::IGraphicsCaptureItem *item = nullptr;
    ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool *pool = nullptr;
    ABI::Windows::Graphics::Capture::IGraphicsCaptureSession *session = nullptr;
    HWND target_hwnd = nullptr;
    ABI::Windows::Graphics::SizeInt32 pool_size{0, 0};
    bool ro_inited = false;
    bool initialized = false;

    void release() {
        if (session) {
            ABI::Windows::Foundation::IClosable *cl = nullptr;
            if (SUCCEEDED(session->QueryInterface(__uuidof(ABI::Windows::Foundation::IClosable), reinterpret_cast<void**>(&cl))) && cl) {
                cl->Close();
                cl->Release();
            }
            session->Release();
            session = nullptr;
        }
        if (pool) {
            ABI::Windows::Foundation::IClosable *cl = nullptr;
            if (SUCCEEDED(pool->QueryInterface(__uuidof(ABI::Windows::Foundation::IClosable), reinterpret_cast<void**>(&cl))) && cl) {
                cl->Close();
                cl->Release();
            }
            pool->Release();
            pool = nullptr;
        }
        if (item) { item->Release(); item = nullptr; }
        if (winrt_device) { winrt_device->Release(); winrt_device = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (device) { device->Release(); device = nullptr; }
        if (ro_inited) {
            RoUninitialize();
            ro_inited = false;
        }
        target_hwnd = nullptr;
        pool_size = {0, 0};
        initialized = false;
    }

    ~wgc_window_capturer_t() {
        release();
    }

    bool init_for_window(HWND hwnd) {
        if (initialized && target_hwnd == hwnd && pool && session && device && ctx) {
            return true;
        }
        release();
        if (!hwnd || !IsWindow(hwnd)) return false;

        if (!ro_inited) {
            HRESULT rhr = RoInitialize(RO_INIT_MULTITHREADED);
            if (SUCCEEDED(rhr) || rhr == S_FALSE) {
                ro_inited = true;
            }
        }

        D3D_FEATURE_LEVEL fl_out = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &device, &fl_out, &ctx);
        if (FAILED(hr) || !device || !ctx) {
            release();
            return false;
        }

        IDXGIDevice *dxgi_dev = nullptr;
        hr = device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_dev));
        if (FAILED(hr) || !dxgi_dev) {
            release();
            return false;
        }

        using CreateD3D11DeviceFn = HRESULT (WINAPI *)(IDXGIDevice*, IInspectable**);
        HMODULE d3d11_mod = GetModuleHandleW(L"d3d11.dll");
        if (!d3d11_mod) d3d11_mod = LoadLibraryW(L"d3d11.dll");
        auto fn_create_winrt_dev = d3d11_mod
            ? reinterpret_cast<CreateD3D11DeviceFn>(GetProcAddress(d3d11_mod, "CreateDirect3D11DeviceFromDXGIDevice"))
            : nullptr;

        IInspectable *insp_dev = nullptr;
        if (!fn_create_winrt_dev || FAILED(fn_create_winrt_dev(dxgi_dev, &insp_dev)) || !insp_dev) {
            dxgi_dev->Release();
            release();
            return false;
        }
        dxgi_dev->Release();

        hr = insp_dev->QueryInterface(
            __uuidof(ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice),
            reinterpret_cast<void**>(&winrt_device));
        insp_dev->Release();
        if (FAILED(hr) || !winrt_device) {
            release();
            return false;
        }

        HSTRING hstr_item = nullptr;
        HSTRING_HEADER hdr_item{};
        const wchar_t *cls_item = L"Windows.Graphics.Capture.GraphicsCaptureItem";
        WindowsCreateStringReference(cls_item, static_cast<UINT32>(wcslen(cls_item)), &hdr_item, &hstr_item);

        IGraphicsCaptureItemInterop *interop = nullptr;
        hr = RoGetActivationFactory(hstr_item, __uuidof(IGraphicsCaptureItemInterop), reinterpret_cast<void**>(&interop));
        if (FAILED(hr) || !interop) {
            release();
            return false;
        }
        hr = interop->CreateForWindow(
            hwnd,
            __uuidof(ABI::Windows::Graphics::Capture::IGraphicsCaptureItem),
            reinterpret_cast<void**>(&item));
        interop->Release();
        if (FAILED(hr) || !item) {
            release();
            return false;
        }

        ABI::Windows::Graphics::SizeInt32 sz{0, 0};
        if (FAILED(item->get_Size(&sz)) || sz.Width <= 0 || sz.Height <= 0) {
            release();
            return false;
        }

        HSTRING hstr_pool = nullptr;
        HSTRING_HEADER hdr_pool{};
        const wchar_t *cls_pool = L"Windows.Graphics.Capture.Direct3D11CaptureFramePool";
        WindowsCreateStringReference(cls_pool, static_cast<UINT32>(wcslen(cls_pool)), &hdr_pool, &hstr_pool);

        ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2 *pool_statics = nullptr;
        hr = RoGetActivationFactory(
            hstr_pool,
            __uuidof(ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2),
            reinterpret_cast<void**>(&pool_statics));
        if (FAILED(hr) || !pool_statics) {
            release();
            return false;
        }

        hr = pool_statics->CreateFreeThreaded(
            winrt_device,
            ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized,
            2, sz, &pool);
        pool_statics->Release();
        if (FAILED(hr) || !pool) {
            release();
            return false;
        }

        hr = pool->CreateCaptureSession(item, &session);
        if (FAILED(hr) || !session) {
            release();
            return false;
        }

        ABI::Windows::Graphics::Capture::IGraphicsCaptureSession3 *sess3 = nullptr;
        if (SUCCEEDED(session->QueryInterface(
                __uuidof(ABI::Windows::Graphics::Capture::IGraphicsCaptureSession3),
                reinterpret_cast<void**>(&sess3))) && sess3) {
            sess3->put_IsBorderRequired(false);
            sess3->Release();
        }

        if (FAILED(session->StartCapture())) {
            release();
            return false;
        }

        target_hwnd = hwnd;
        pool_size = sz;
        initialized = true;
        qDebug() << "WGC per-window GPU capture started for HWND" << hwnd << "size:" << sz.Width << "x" << sz.Height;
        return true;
    }

    // Grab latest GPU frame directly into AVFrame(NV12) via D3D11 VideoProcessor (zero overlap!)
    bool capture_to_nv12(d3d11_gpu_nv12_scaler_t &scaler, int dst_w, int dst_h, AVFrame *dst_nv12, bool &got_new) {
        got_new = false;
        if (!initialized || !pool || !device || !ctx) return false;

        ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame *latest = nullptr;
        while (true) {
            ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame *next = nullptr;
            if (FAILED(pool->TryGetNextFrame(&next)) || !next) break;
            if (latest) latest->Release();
            latest = next;
        }
        if (!latest) return true;

        ABI::Windows::Graphics::SizeInt32 csz{0, 0};
        if (SUCCEEDED(latest->get_ContentSize(&csz)) && csz.Width > 0 && csz.Height > 0) {
            if (csz.Width != pool_size.Width || csz.Height != pool_size.Height) {
                pool->Recreate(
                    winrt_device,
                    ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized,
                    2, csz);
                pool_size = csz;
            }
        }

        ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface *surf = nullptr;
        bool ok = false;
        if (SUCCEEDED(latest->get_Surface(&surf)) && surf) {
            Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess *access = nullptr;
            if (SUCCEEDED(surf->QueryInterface(
                    __uuidof(Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess),
                    reinterpret_cast<void**>(&access))) && access) {
                ID3D11Texture2D *tex = nullptr;
                if (SUCCEEDED(access->GetInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
                    ok = scaler.convert_to_nv12_frame(device, ctx, tex, dst_w, dst_h, dst_nv12);
                    tex->Release();
                }
                access->Release();
            }
            surf->Release();
        }

        latest->Release();
        got_new = ok;
        return true;
    }
};

#endif // Q_OS_WIN
#endif // STREAM_CAPTURE_WIN_H
