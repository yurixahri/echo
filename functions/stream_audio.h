#ifndef CLIENT_STREAM_AUDIO_H
#define CLIENT_STREAM_AUDIO_H

#include <QObject>
#include <QThread>
#include <QTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <QByteArray>
#include <QAudioSink>
#include <QAudioFormat>
#include <QAudioDevice>
#include <QMediaDevices>
#include <QIODevice>
#include <QDebug>
#include <QMetaObject>
#include <opus/opus.h>
#include <atomic>
#include <vector>
#include <algorithm>
#include <cstring>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <initguid.h>
#elif defined(Q_OS_LINUX)
#include <dlfcn.h>
#endif

#include "common/types.h"
#include "functions/voice.h"

constexpr int STREAM_AUDIO_SAMPLE_RATE = 48000;
constexpr int STREAM_AUDIO_CHANNELS = 2;
constexpr int STREAM_AUDIO_FRAME_SAMPLES = 960; // 20ms @ 48kHz
constexpr int STREAM_AUDIO_FRAME_BYTES = STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS * sizeof(int16_t);
constexpr int STREAM_AUDIO_BITRATE_BPS = 96000;

#ifdef Q_OS_WIN
// MinGW-safe definitions for Windows 10 20348+ / Windows 11 Per-Process Audio Loopback
namespace echo_wasapi {
    static constexpr wchar_t kVirtualProcessLoopbackDev[] = L"VAD\\Process_Loopback";
    // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: {00000003-0000-0010-8000-00AA00389B71}
    static const GUID kSubFormatIeeeFloat =
        { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
    // KSDATAFORMAT_SUBTYPE_PCM: {00000001-0000-0010-8000-00AA00389B71}
    static const GUID kSubFormatPcm =
        { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

    enum ActivationType : int {
        kActivationTypeDefault = 0,
        kActivationTypeProcessLoopback = 1
    };

    enum ProcessLoopbackMode : int {
        kIncludeTargetProcessTree = 0,
        kExcludeTargetProcessTree = 1
    };

    struct ProcessLoopbackParams {
        DWORD TargetProcessId;
        ProcessLoopbackMode ProcessLoopbackMode;
    };

    struct ActivationParams {
        ActivationType ActivationType;
        union {
            ProcessLoopbackParams ProcessLoopbackParams;
        };
    };

    // IID_IActivateAudioInterfaceCompletionHandler: {41D949AB-9862-444A-80F6-C261334DA5EB}
    static const GUID kIID_CompletionHandler =
        { 0x41d949ab, 0x9862, 0x444a, { 0x80, 0xf6, 0xc2, 0x61, 0x33, 0x4d, 0xa5, 0xeb } };
    // IID_IAgileObject: {94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90}
    static const GUID kIID_AgileObject =
        { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };

    class ProcessLoopbackHandler : public IActivateAudioInterfaceCompletionHandler {
    public:
        HANDLE done_event = nullptr;
        HRESULT activate_hr = E_FAIL;
        IAudioClient *audio_client = nullptr;
        std::atomic<ULONG> ref_count{1};

        ProcessLoopbackHandler() {
            done_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        ~ProcessLoopbackHandler() {
            if (audio_client) { audio_client->Release(); audio_client = nullptr; }
            if (done_event) { CloseHandle(done_event); done_event = nullptr; }
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
            if (!ppv) return E_POINTER;
            if (IsEqualIID(riid, IID_IUnknown) ||
                IsEqualIID(riid, kIID_CompletionHandler) ||
                IsEqualIID(riid, kIID_AgileObject)) {
                *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_count; }
        ULONG STDMETHODCALLTYPE Release() override {
            ULONG c = --ref_count;
            if (c == 0) delete this;
            return c;
        }
        HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) override {
            HRESULT hr_res = E_FAIL;
            IUnknown *unk = nullptr;
            if (op && SUCCEEDED(op->GetActivateResult(&hr_res, &unk)) && SUCCEEDED(hr_res) && unk) {
                unk->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void**>(&audio_client));
                unk->Release();
                activate_hr = audio_client ? S_OK : E_NOINTERFACE;
            } else {
                activate_hr = FAILED(hr_res) ? hr_res : E_FAIL;
            }
            if (done_event) SetEvent(done_event);
            return S_OK;
        }
    };

    inline IAudioClient* activate_process_loopback_client(DWORD target_pid) {
        if (target_pid == 0) return nullptr;
        HMODULE mod = LoadLibraryW(L"mmdevapi.dll");
        if (!mod) return nullptr;

        using ActivateFn = HRESULT (WINAPI *)(
            LPCWSTR, REFIID, PROPVARIANT*,
            IActivateAudioInterfaceCompletionHandler*,
            IActivateAudioInterfaceAsyncOperation**);
        auto fn = reinterpret_cast<ActivateFn>(GetProcAddress(mod, "ActivateAudioInterfaceAsync"));
        if (!fn) {
            FreeLibrary(mod);
            return nullptr;
        }

        ActivationParams params{};
        params.ActivationType = kActivationTypeProcessLoopback;
        params.ProcessLoopbackParams.TargetProcessId = target_pid;
        params.ProcessLoopbackParams.ProcessLoopbackMode = kIncludeTargetProcessTree;

        PROPVARIANT prop{};
        prop.vt = VT_BLOB;
        prop.blob.cbSize = sizeof(params);
        prop.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

        auto *handler = new ProcessLoopbackHandler();
        IActivateAudioInterfaceAsyncOperation *op = nullptr;
        HRESULT hr = fn(kVirtualProcessLoopbackDev, __uuidof(IAudioClient), &prop, handler, &op);
        IAudioClient *result = nullptr;
        if (SUCCEEDED(hr) && op) {
            WaitForSingleObject(handler->done_event, 2000);
            if (SUCCEEDED(handler->activate_hr) && handler->audio_client) {
                result = handler->audio_client;
                result->AddRef();
            }
            op->Release();
        }
        handler->Release();
        FreeLibrary(mod);
        return result;
    }

    inline IAudioClient* activate_system_loopback_client() {
        IMMDeviceEnumerator *enumerator = nullptr;
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
        if (FAILED(hr) || !enumerator) return nullptr;

        IMMDevice *device = nullptr;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        enumerator->Release();
        if (FAILED(hr) || !device) return nullptr;

        IAudioClient *client = nullptr;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
        device->Release();
        return SUCCEEDED(hr) ? client : nullptr;
    }
}
#endif

// ============================================================================
// Stream Audio Capturer (WASAPI Per-Process / System Loopback -> Opus Stereo)
// ============================================================================

class StreamAudioCaptureThread : public QThread {
public:
    std::atomic<bool> running{false};
    uint32_t target_pid = 0;

    void start_capture(uint32_t pid) {
        stop_capture();
        target_pid = pid;
        running.store(true);
        start(QThread::HighPriority);
    }

    void stop_capture() {
        running.store(false);
        if (isRunning()) {
            wait(2000);
        }
    }

    ~StreamAudioCaptureThread() override {
        stop_capture();
    }

protected:
    void run() override {
#ifdef Q_OS_WIN
        HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        int opus_err = OPUS_OK;
        OpusEncoder *enc = opus_encoder_create(
            STREAM_AUDIO_SAMPLE_RATE, STREAM_AUDIO_CHANNELS, OPUS_APPLICATION_AUDIO, &opus_err);
        if (!enc || opus_err != OPUS_OK) {
            if (SUCCEEDED(co_hr)) CoUninitialize();
            return;
        }
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(STREAM_AUDIO_BITRATE_BPS));
        opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = STREAM_AUDIO_CHANNELS;
        wfx.nSamplesPerSec = STREAM_AUDIO_SAMPLE_RATE;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = wfx.nChannels * (wfx.wBitsPerSample / 8);
        wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

        std::vector<int16_t> pcm_accum;
        pcm_accum.reserve(STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS * 4);
        unsigned char opus_out[1024];

        while (running.load()) {
            IAudioClient *ac = nullptr;
            bool using_process_loopback = false;
            if (target_pid != 0) {
                ac = echo_wasapi::activate_process_loopback_client(static_cast<DWORD>(target_pid));
                if (ac) using_process_loopback = true;
            }
            if (!ac) {
                ac = echo_wasapi::activate_system_loopback_client();
            }
            if (!ac) {
                msleep(300);
                continue;
            }

            WAVEFORMATEX *mix_fmt = nullptr;
            WAVEFORMATEX *use_fmt = &wfx;
            if (!using_process_loopback) {
                if (SUCCEEDED(ac->GetMixFormat(&mix_fmt)) && mix_fmt) {
                    use_fmt = mix_fmt;
                }
            }

            // NOTE: AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM is invalid with LOOPBACK on Windows WASAPI!
            DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK;
            REFERENCE_TIME buf_duration = 1000000; // 100ms
            HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, buf_duration, 0, use_fmt, nullptr);
            if (FAILED(hr)) {
                qWarning() << "Stream audio WASAPI Initialize failed, hr =" << Qt::hex << static_cast<unsigned long>(hr)
                           << "process_loopback =" << using_process_loopback;
                if (mix_fmt) { CoTaskMemFree(mix_fmt); mix_fmt = nullptr; }
                ac->Release();
                // If process loopback failed Initialize, retry with system loopback
                if (using_process_loopback) {
                    target_pid = 0;
                    continue;
                }
                msleep(300);
                continue;
            }

            int src_rate = static_cast<int>(use_fmt->nSamplesPerSec);
            int src_ch = qMax(1, static_cast<int>(use_fmt->nChannels));
            int src_bits = static_cast<int>(use_fmt->wBitsPerSample);
            bool src_is_float = false;
            if (use_fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
                src_is_float = true;
            } else if (use_fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && use_fmt->cbSize >= 22) {
                const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(use_fmt);
                if (IsEqualGUID(ext->SubFormat, echo_wasapi::kSubFormatIeeeFloat)) {
                    src_is_float = true;
                }
            }
            if (mix_fmt) { CoTaskMemFree(mix_fmt); mix_fmt = nullptr; }

            IAudioCaptureClient *cap = nullptr;
            hr = ac->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&cap));
            if (FAILED(hr) || !cap) {
                ac->Release();
                msleep(300);
                continue;
            }

            if (FAILED(ac->Start())) {
                cap->Release();
                ac->Release();
                msleep(300);
                continue;
            }

            qDebug() << "Stream audio capture started:"
                     << (using_process_loopback ? QString("Per-App Process Loopback (PID %1)").arg(target_pid)
                                                : QString("System Loopback"))
                     << "rate:" << src_rate << "ch:" << src_ch << "bits:" << src_bits << "float:" << src_is_float;

            pcm_accum.clear();
            bool device_lost = false;
            std::vector<int16_t> tmp_stereo;

            while (running.load() && !device_lost) {
                UINT32 pkt_len = 0;
                hr = cap->GetNextPacketSize(&pkt_len);
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                    device_lost = true;
                    break;
                }
                if (pkt_len == 0) {
                    msleep(5);
                    continue;
                }

                while (pkt_len > 0 && running.load()) {
                    BYTE *data = nullptr;
                    UINT32 num_frames = 0;
                    DWORD buf_flags = 0;
                    hr = cap->GetBuffer(&data, &num_frames, &buf_flags, nullptr, nullptr);
                    if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                        device_lost = true;
                        break;
                    }

                    if (num_frames > 0) {
                        tmp_stereo.resize(static_cast<size_t>(num_frames) * 2);
                        if ((buf_flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                            std::fill(tmp_stereo.begin(), tmp_stereo.end(), static_cast<int16_t>(0));
                        } else if (src_is_float && src_bits == 32) {
                            const float *f = reinterpret_cast<const float*>(data);
                            for (UINT32 i = 0; i < num_frames; ++i) {
                                float fl = f[static_cast<size_t>(i) * src_ch];
                                float fr = (src_ch >= 2) ? f[static_cast<size_t>(i) * src_ch + 1] : fl;
                                fl = qBound(-1.0f, fl, 1.0f);
                                fr = qBound(-1.0f, fr, 1.0f);
                                tmp_stereo[static_cast<size_t>(i) * 2] = static_cast<int16_t>(std::lround(fl * 32767.0f));
                                tmp_stereo[static_cast<size_t>(i) * 2 + 1] = static_cast<int16_t>(std::lround(fr * 32767.0f));
                            }
                        } else if (!src_is_float && src_bits == 16) {
                            const int16_t *s = reinterpret_cast<const int16_t*>(data);
                            for (UINT32 i = 0; i < num_frames; ++i) {
                                int16_t sl = s[static_cast<size_t>(i) * src_ch];
                                int16_t sr = (src_ch >= 2) ? s[static_cast<size_t>(i) * src_ch + 1] : sl;
                                tmp_stereo[static_cast<size_t>(i) * 2] = sl;
                                tmp_stereo[static_cast<size_t>(i) * 2 + 1] = sr;
                            }
                        } else if (!src_is_float && src_bits == 32) {
                            const int32_t *s = reinterpret_cast<const int32_t*>(data);
                            for (UINT32 i = 0; i < num_frames; ++i) {
                                int16_t sl = static_cast<int16_t>(s[static_cast<size_t>(i) * src_ch] >> 16);
                                int16_t sr = (src_ch >= 2) ? static_cast<int16_t>(s[static_cast<size_t>(i) * src_ch + 1] >> 16) : sl;
                                tmp_stereo[static_cast<size_t>(i) * 2] = sl;
                                tmp_stereo[static_cast<size_t>(i) * 2 + 1] = sr;
                            }
                        } else {
                            std::fill(tmp_stereo.begin(), tmp_stereo.end(), static_cast<int16_t>(0));
                        }

                        if (src_rate == STREAM_AUDIO_SAMPLE_RATE || src_rate <= 0) {
                            pcm_accum.insert(pcm_accum.end(), tmp_stereo.begin(), tmp_stereo.end());
                        } else {
                            // Lightweight linear resample to 48000 Hz stereo
                            double ratio = static_cast<double>(src_rate) / static_cast<double>(STREAM_AUDIO_SAMPLE_RATE);
                            size_t out_frames = static_cast<size_t>(std::max(1.0, std::floor(static_cast<double>(num_frames) / ratio)));
                            for (size_t of = 0; of < out_frames; ++of) {
                                double pos = static_cast<double>(of) * ratio;
                                size_t i0 = qMin(static_cast<size_t>(pos), static_cast<size_t>(num_frames - 1));
                                size_t i1 = qMin(i0 + 1, static_cast<size_t>(num_frames - 1));
                                double frac = pos - static_cast<double>(i0);
                                double l = tmp_stereo[i0 * 2] * (1.0 - frac) + tmp_stereo[i1 * 2] * frac;
                                double r = tmp_stereo[i0 * 2 + 1] * (1.0 - frac) + tmp_stereo[i1 * 2 + 1] * frac;
                                pcm_accum.push_back(static_cast<int16_t>(qBound(-32768.0, std::round(l), 32767.0)));
                                pcm_accum.push_back(static_cast<int16_t>(qBound(-32768.0, std::round(r), 32767.0)));
                            }
                        }
                    }

                    cap->ReleaseBuffer(num_frames);

                    const size_t frame_samples_total = STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS;
                    while (pcm_accum.size() >= frame_samples_total) {
                        // Skip pure digital silence to save UDP bandwidth
                        bool has_sound = false;
                        for (size_t i = 0; i < frame_samples_total; ++i) {
                            if (pcm_accum[i] > 2 || pcm_accum[i] < -2) {
                                has_sound = true;
                                break;
                            }
                        }

                        if (has_sound) {
                            int encoded_bytes = opus_encode(
                                enc, pcm_accum.data(), STREAM_AUDIO_FRAME_SAMPLES,
                                opus_out, sizeof(opus_out));
                            if (encoded_bytes > 0 && encoded_bytes <= VOICE_MAX_AUDIO_PAYLOAD) {
                                QByteArray payload(reinterpret_cast<const char*>(opus_out), encoded_bytes);
                                voice_send_stream_packet(STREAM_AUDIO_DATA, payload);
                            }
                        }

                        pcm_accum.erase(pcm_accum.begin(), pcm_accum.begin() + static_cast<ptrdiff_t>(frame_samples_total));
                    }

                    hr = cap->GetNextPacketSize(&pkt_len);
                    if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                        device_lost = true;
                        break;
                    }
                }
            }

            ac->Stop();
            cap->Release();
            ac->Release();
            if (device_lost && running.load()) {
                msleep(250);
            }
        }

        opus_encoder_destroy(enc);
        if (SUCCEEDED(co_hr)) CoUninitialize();
#elif defined(Q_OS_LINUX)
        // Runtime-loaded libpulse-simple (works on both PulseAudio and PipeWire-Pulse)
        void *lib = dlopen("libpulse-simple.so.0", RTLD_LAZY);
        if (!lib) {
            qWarning() << "Stream audio capture: libpulse-simple.so.0 not available.";
            return;
        }

        struct pa_sample_spec_t {
            int format;     // PA_SAMPLE_S16LE = 3
            uint32_t rate;
            uint8_t channels;
        };
        struct pa_buffer_attr_t {
            uint32_t maxlength;
            uint32_t tlength;
            uint32_t prebuf;
            uint32_t minreq;
            uint32_t fragsize;
        };

        using PaNewFn = void*(*)(const char*, const char*, int, const char*, const char*,
                                 const pa_sample_spec_t*, const void*, const pa_buffer_attr_t*, int*);
        using PaReadFn = int(*)(void*, void*, size_t, int*);
        using PaFreeFn = void(*)(void*);

        auto fn_new = reinterpret_cast<PaNewFn>(dlsym(lib, "pa_simple_new"));
        auto fn_read = reinterpret_cast<PaReadFn>(dlsym(lib, "pa_simple_read"));
        auto fn_free = reinterpret_cast<PaFreeFn>(dlsym(lib, "pa_simple_free"));
        if (!fn_new || !fn_read || !fn_free) {
            dlclose(lib);
            return;
        }

        int opus_err = OPUS_OK;
        OpusEncoder *enc = opus_encoder_create(
            STREAM_AUDIO_SAMPLE_RATE, STREAM_AUDIO_CHANNELS, OPUS_APPLICATION_AUDIO, &opus_err);
        if (!enc || opus_err != OPUS_OK) {
            dlclose(lib);
            return;
        }
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(STREAM_AUDIO_BITRATE_BPS));
        opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));

        pa_sample_spec_t ss{};
        ss.format = 3; // PA_SAMPLE_S16LE
        ss.rate = STREAM_AUDIO_SAMPLE_RATE;
        ss.channels = STREAM_AUDIO_CHANNELS;

        pa_buffer_attr_t attr{};
        attr.maxlength = static_cast<uint32_t>(-1);
        attr.tlength = static_cast<uint32_t>(-1);
        attr.prebuf = static_cast<uint32_t>(-1);
        attr.minreq = static_cast<uint32_t>(-1);
        attr.fragsize = STREAM_AUDIO_FRAME_BYTES;

        int pa_err = 0;
        void *pa = fn_new(nullptr, "Echo", 2 /*PA_STREAM_RECORD*/, "@DEFAULT_MONITOR@",
                          "Stream Audio Loopback", &ss, nullptr, &attr, &pa_err);
        if (!pa) {
            qWarning() << "Stream audio capture: pa_simple_new failed (err=" << pa_err << ")";
            opus_encoder_destroy(enc);
            dlclose(lib);
            return;
        }

        qDebug() << "Stream audio capture started: PulseAudio/PipeWire @DEFAULT_MONITOR@ (48kHz stereo)";
        int16_t pcm[STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS];
        unsigned char opus_out[1024];
        const size_t total_samples = STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS;

        while (running.load()) {
            if (fn_read(pa, pcm, sizeof(pcm), &pa_err) < 0) {
                msleep(50);
                continue;
            }
            bool has_sound = false;
            for (size_t i = 0; i < total_samples; ++i) {
                if (pcm[i] > 2 || pcm[i] < -2) {
                    has_sound = true;
                    break;
                }
            }
            if (has_sound) {
                int encoded_bytes = opus_encode(
                    enc, pcm, STREAM_AUDIO_FRAME_SAMPLES, opus_out, sizeof(opus_out));
                if (encoded_bytes > 0 && encoded_bytes <= VOICE_MAX_AUDIO_PAYLOAD) {
                    QByteArray payload(reinterpret_cast<const char*>(opus_out), encoded_bytes);
                    voice_send_stream_packet(STREAM_AUDIO_DATA, payload);
                }
            }
        }

        fn_free(pa);
        opus_encoder_destroy(enc);
        dlclose(lib);
#endif
    }
};

// ============================================================================
// Stream Audio Player (Opus Stereo 48kHz -> QAudioSink on dedicated thread)
// ============================================================================

struct stream_audio_player_t {
    QThread thread;
    QObject *context = nullptr;
    QAudioSink *sink = nullptr;
    QIODevice *out_io = nullptr;
    QTimer *play_timer = nullptr;
    QMediaDevices *dev_watcher = nullptr;
    QByteArray current_dev_id;
    OpusDecoder *decoder = nullptr;
    bool sink_uses_float = false;

    QMutex mutex;
    uint64_t watching_streamer_id = 0;
    QQueue<QByteArray> queue;
    std::atomic<int> volume_pct{100};
    std::atomic<bool> muted{false};

    stream_audio_player_t() {
        thread.setObjectName("StreamAudioOut");
        context = new QObject();
        context->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
        thread.start(QThread::HighPriority);
    }

    ~stream_audio_player_t() {
        shutdown();
    }

    void close_sink_on_thread() {
        if (play_timer) {
            play_timer->stop();
            delete play_timer;
            play_timer = nullptr;
        }
        if (dev_watcher) {
            dev_watcher->disconnect();
            delete dev_watcher;
            dev_watcher = nullptr;
        }
        if (sink) {
            QAudioSink *old_sink = sink;
            sink = nullptr;
            out_io = nullptr;
            old_sink->disconnect();
            old_sink->reset();
            old_sink->deleteLater();
        }
        if (decoder) {
            opus_decoder_destroy(decoder);
            decoder = nullptr;
        }
        current_dev_id.clear();
    }

    void ensure_sink_on_thread() {
        QAudioDevice dev;
        {
            QMutexLocker lk(&media_devices_mutex());
            dev = QMediaDevices::defaultAudioOutput();
        }
        if (dev.isNull()) {
            if (sink) {
                QAudioSink *old_sink = sink;
                sink = nullptr;
                out_io = nullptr;
                old_sink->disconnect();
                old_sink->reset();
                old_sink->deleteLater();
                current_dev_id.clear();
            }
            return;
        }

        if (sink && out_io && current_dev_id == dev.id() && sink->state() != QAudio::StoppedState) {
            return;
        }

        if (sink) {
            QAudioSink *old_sink = sink;
            sink = nullptr;
            out_io = nullptr;
            old_sink->disconnect();
            old_sink->reset();
            old_sink->deleteLater();
        }

        QAudioFormat fmt;
        fmt.setSampleRate(STREAM_AUDIO_SAMPLE_RATE);
        fmt.setChannelCount(STREAM_AUDIO_CHANNELS);
        fmt.setSampleFormat(QAudioFormat::Int16);
        sink_uses_float = false;

        if (!dev.isFormatSupported(fmt)) {
            QAudioFormat ffmt = fmt;
            ffmt.setSampleFormat(QAudioFormat::Float);
            if (dev.isFormatSupported(ffmt)) {
                fmt = ffmt;
                sink_uses_float = true;
            }
        }

        sink = new QAudioSink(dev, fmt, context);
        int frame_bytes = STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS * (sink_uses_float ? 4 : 2);
        sink->setBufferSize(frame_bytes * 8);
        out_io = sink->start();
        current_dev_id = dev.id();
    }

    void drain_audio_on_thread() {
        if (!decoder) return;
        if (!out_io || !sink || sink->state() == QAudio::StoppedState) {
            ensure_sink_on_thread();
        }
        if (!out_io || !sink) return;

        int16_t pcm[STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS];
        float pcm_f[STREAM_AUDIO_FRAME_SAMPLES * STREAM_AUDIO_CHANNELS];
        while (true) {
            QByteArray pkt;
            {
                QMutexLocker lk(&mutex);
                if (queue.isEmpty()) break;
                pkt = queue.dequeue();
            }

            if (muted.load() || volume_pct.load() <= 0) {
                continue;
            }

            int decoded = opus_decode(
                decoder,
                reinterpret_cast<const unsigned char*>(pkt.constData()),
                pkt.size(),
                pcm,
                STREAM_AUDIO_FRAME_SAMPLES,
                0);
            if (decoded <= 0) continue;

            int vol = qBound(0, volume_pct.load(), 150);
            int total = decoded * STREAM_AUDIO_CHANNELS;
            if (sink_uses_float) {
                float gain = (static_cast<float>(vol) / 100.0f) / 32768.0f;
                for (int i = 0; i < total; ++i) {
                    pcm_f[i] = qBound(-1.0f, static_cast<float>(pcm[i]) * gain, 1.0f);
                }
                qint64 bytes = static_cast<qint64>(total) * static_cast<qint64>(sizeof(float));
                if (sink->bytesFree() >= bytes) {
                    out_io->write(reinterpret_cast<const char*>(pcm_f), bytes);
                }
            } else {
                if (vol != 100) {
                    float gain = static_cast<float>(vol) / 100.0f;
                    for (int i = 0; i < total; ++i) {
                        int s = static_cast<int>(std::lround(pcm[i] * gain));
                        pcm[i] = static_cast<int16_t>(qBound(-32768, s, 32767));
                    }
                }
                qint64 bytes = static_cast<qint64>(total) * static_cast<qint64>(sizeof(int16_t));
                if (sink->bytesFree() >= bytes) {
                    out_io->write(reinterpret_cast<const char*>(pcm), bytes);
                }
            }
        }
    }

    void set_watching(uint64_t streamer_id) {
        {
            QMutexLocker lk(&mutex);
            watching_streamer_id = streamer_id;
            queue.clear();
        }
        if (!context || !thread.isRunning()) return;
        QMetaObject::invokeMethod(context, [this, streamer_id]() {
            close_sink_on_thread();
            if (streamer_id == 0) return;

            int err = OPUS_OK;
            decoder = opus_decoder_create(STREAM_AUDIO_SAMPLE_RATE, STREAM_AUDIO_CHANNELS, &err);
            if (!decoder || err != OPUS_OK) {
                decoder = nullptr;
                return;
            }

            ensure_sink_on_thread();

            play_timer = new QTimer(context);
            play_timer->setTimerType(Qt::PreciseTimer);
            QObject::connect(play_timer, &QTimer::timeout, context, [this]() {
                drain_audio_on_thread();
            });
            play_timer->start(10);
        }, Qt::QueuedConnection);
    }

    void on_audio_outputs_changed() {
        if (!thread.isRunning() || !context) return;
        QMetaObject::invokeMethod(context, [this]() {
            if (decoder) {
                ensure_sink_on_thread();
            }
        }, Qt::QueuedConnection);
    }

    void push_packet(uint64_t streamer_id, const QByteArray &opus_payload) {
        if (opus_payload.isEmpty()) return;
        QMutexLocker lk(&mutex);
        if (watching_streamer_id == 0 || watching_streamer_id != streamer_id) return;
        constexpr int max_q = 12;
        while (queue.size() >= max_q) {
            queue.dequeue();
        }
        queue.enqueue(opus_payload);
    }

    void shutdown() {
        if (!thread.isRunning() || !context) return;
        set_watching(0);
        QMetaObject::invokeMethod(context, [this]() {
            close_sink_on_thread();
        }, Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
        context = nullptr;
    }
};

#endif // CLIENT_STREAM_AUDIO_H
