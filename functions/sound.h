#ifndef SOUND_H
#define SOUND_H

#include <QFile>
#include <QCoreApplication>
#include <QThread>
#include <QMetaObject>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QMutex>
#include <QMutexLocker>
#include <QtEndian>
#include <atomic>
#include "utils/config.h"

#ifdef Q_OS_LINUX
#include <dlfcn.h>
#include <thread>
#include <cstring>
#else
#include <QSoundEffect>
#include <QUrl>
#endif

inline QMutex &media_devices_mutex() {
    static QMutex m;
    return m;
}

template <typename Fn>
inline void sound_run_on_main_thread(Fn &&fn) {
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) return;
    if (QThread::currentThread() == app->thread()) {
        fn();
    } else {
        QMetaObject::invokeMethod(app, std::forward<Fn>(fn), Qt::QueuedConnection);
    }
}

#ifdef Q_OS_LINUX

struct sound_wav_pcm_t {
    QByteArray pcm;
    uint32_t sample_rate = 48000;
    uint8_t channels = 2;
    uint16_t bits_per_sample = 16;
    uint16_t audio_format = 1; // 1 = PCM, 3 = IEEE float
    bool valid = false;
};

inline sound_wav_pcm_t sound_load_wav(const QString &path) {
    sound_wav_pcm_t out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return out;
    QByteArray raw = f.readAll();
    if (raw.size() < 44) return out;
    const uchar *p = reinterpret_cast<const uchar *>(raw.constData());
    if (std::memcmp(p, "RIFF", 4) != 0 || std::memcmp(p + 8, "WAVE", 4) != 0) return out;

    bool have_fmt = false;
    int pos = 12;
    while (pos + 8 <= raw.size()) {
        const uchar *ch = p + pos;
        uint32_t chunk_size = qFromLittleEndian<uint32_t>(ch + 4);
        int data_pos = pos + 8;
        if (data_pos + (int)chunk_size > raw.size()) {
            chunk_size = (uint32_t)(raw.size() - data_pos);
        }
        if (std::memcmp(ch, "fmt ", 4) == 0 && chunk_size >= 16) {
            out.audio_format = qFromLittleEndian<uint16_t>(p + data_pos);
            out.channels = (uint8_t)qFromLittleEndian<uint16_t>(p + data_pos + 2);
            out.sample_rate = qFromLittleEndian<uint32_t>(p + data_pos + 4);
            out.bits_per_sample = qFromLittleEndian<uint16_t>(p + data_pos + 14);
            have_fmt = true;
        } else if (std::memcmp(ch, "data", 4) == 0 && have_fmt && chunk_size > 0) {
            out.pcm = QByteArray(raw.constData() + data_pos, (int)chunk_size);
            out.valid = ((out.audio_format == 1 && out.bits_per_sample == 16) ||
                         (out.audio_format == 3 && out.bits_per_sample == 32)) &&
                        out.sample_rate > 0 && out.channels > 0;
            break;
        }
        pos = data_pos + (int)chunk_size + (chunk_size & 1);
    }
    return out;
}

struct sound_pulse_api_t {
    struct pa_simple;
    struct pa_sample_spec {
        int format;
        uint32_t rate;
        uint8_t channels;
    };
    using fn_new_t = pa_simple* (*)(const char*, const char*, int, const char*, const char*,
                                    const pa_sample_spec*, const void*, const void*, int*);
    using fn_write_t = int (*)(pa_simple*, const void*, size_t, int*);
    using fn_drain_t = int (*)(pa_simple*, int*);
    using fn_free_t = void (*)(pa_simple*);

    void *handle = nullptr;
    fn_new_t fn_new = nullptr;
    fn_write_t fn_write = nullptr;
    fn_drain_t fn_drain = nullptr;
    fn_free_t fn_free = nullptr;
    bool loaded = false;

    sound_pulse_api_t() {
        handle = dlopen("libpulse-simple.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!handle) handle = dlopen("libpulse-simple.so", RTLD_LAZY | RTLD_LOCAL);
        if (!handle) return;
        fn_new = reinterpret_cast<fn_new_t>(dlsym(handle, "pa_simple_new"));
        fn_write = reinterpret_cast<fn_write_t>(dlsym(handle, "pa_simple_write"));
        fn_drain = reinterpret_cast<fn_drain_t>(dlsym(handle, "pa_simple_drain"));
        fn_free = reinterpret_cast<fn_free_t>(dlsym(handle, "pa_simple_free"));
        loaded = (fn_new && fn_write && fn_drain && fn_free);
    }
};

inline sound_pulse_api_t &sound_pulse_api() {
    static sound_pulse_api_t api;
    return api;
}

inline std::atomic<int> &sound_linux_active_plays() {
    static std::atomic<int> cnt{0};
    return cnt;
}

struct sound_manager_t {
    bool initialized = false;
    QByteArray preferred_device_id;
    QByteArray current_device_id;
    float volume = 1.0f;
    sound_wav_pcm_t wav_join;
    sound_wav_pcm_t wav_leave;
    sound_wav_pcm_t wav_poke;
    sound_wav_pcm_t wav_msg;
};

inline sound_manager_t &get_sound_manager() {
    static sound_manager_t mgr;
    return mgr;
}

inline void sound_linux_play_wav(const sound_wav_pcm_t &wav, float vol) {
    if (!wav.valid || vol <= 0.001f) return;
    sound_pulse_api_t &api = sound_pulse_api();
    if (!api.loaded) return;
    if (sound_linux_active_plays().load() >= 4) return;

    QByteArray buf = wav.pcm;
    if (vol < 0.999f) {
        if (wav.audio_format == 1 && wav.bits_per_sample == 16) {
            int16_t *samples = reinterpret_cast<int16_t *>(buf.data());
            int count = buf.size() / 2;
            for (int i = 0; i < count; ++i) {
                int v = static_cast<int>(samples[i] * vol);
                samples[i] = static_cast<int16_t>(qBound(-32768, v, 32767));
            }
        } else if (wav.audio_format == 3 && wav.bits_per_sample == 32) {
            float *samples = reinterpret_cast<float *>(buf.data());
            int count = buf.size() / 4;
            for (int i = 0; i < count; ++i) {
                samples[i] = qBound(-1.0f, samples[i] * vol, 1.0f);
            }
        }
    }

    uint32_t rate = wav.sample_rate;
    uint8_t channels = wav.channels;
    int pa_fmt = (wav.audio_format == 3) ? 5 : 3; // PA_SAMPLE_FLOAT32LE : PA_SAMPLE_S16LE

    sound_linux_active_plays().fetch_add(1);
    std::thread([buf = std::move(buf), rate, channels, pa_fmt]() {
        sound_pulse_api_t &pa = sound_pulse_api();
        sound_pulse_api_t::pa_sample_spec ss{pa_fmt, rate, channels};
        int err = 0;
        // PA_STREAM_PLAYBACK = 1
        auto *s = pa.fn_new(nullptr, "Echo", 1, nullptr, "Notification", &ss, nullptr, nullptr, &err);
        if (s) {
            pa.fn_write(s, buf.constData(), static_cast<size_t>(buf.size()), &err);
            pa.fn_drain(s, &err);
            pa.fn_free(s);
        }
        sound_linux_active_plays().fetch_sub(1);
    }).detach();
}

inline void sound_check_output_device() {
    // On Linux, libpulse-simple automatically routes to the active PipeWire/PulseAudio default sink.
}

inline void sound_set_preferred_device_id(const QByteArray &device_id) {
    sound_run_on_main_thread([device_id]() {
        get_sound_manager().preferred_device_id = device_id;
    });
}

inline void sound_init() {
    sound_manager_t &mgr = get_sound_manager();
    if (mgr.initialized) return;
    mgr.initialized = true;
    QString sounds_dir = QCoreApplication::applicationDirPath() + "/assets/sounds/";
    mgr.wav_join = sound_load_wav(sounds_dir + "voice_join.wav");
    mgr.wav_leave = sound_load_wav(sounds_dir + "voice_leave.wav");
    mgr.wav_poke = sound_load_wav(sounds_dir + "poke.wav");
    mgr.wav_msg = sound_load_wav(sounds_dir + "message.wav");
    mgr.volume = qBound(0.0f, (float)config.sfx_volume / 100.0f, 1.0f);
}

inline void sound_update_volume(int vol_percent) {
    sound_manager_t &mgr = get_sound_manager();
    if (!mgr.initialized) sound_init();
    mgr.volume = qBound(0.0f, (float)vol_percent / 100.0f, 1.0f);
}

inline void sound_play_voice_join() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        sound_linux_play_wav(mgr.wav_join, mgr.volume);
    });
}

inline void sound_play_voice_leave() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        sound_linux_play_wav(mgr.wav_leave, mgr.volume);
    });
}

inline void sound_play_poke() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        sound_linux_play_wav(mgr.wav_poke, mgr.volume);
    });
}

inline void sound_play_message() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        sound_linux_play_wav(mgr.wav_msg, mgr.volume);
    });
}

#else // !Q_OS_LINUX

struct sound_manager_t {
    bool initialized = false;
    QByteArray preferred_device_id;
    QByteArray current_device_id;
    QSoundEffect sfx_join;
    QSoundEffect sfx_leave;
    QSoundEffect sfx_poke;
    QSoundEffect sfx_msg[3];
    int msg_index = 0;
};

inline sound_manager_t &get_sound_manager() {
    static sound_manager_t mgr;
    return mgr;
}

inline QUrl sound_file_url(const QString &base_name) {
    QString sounds_dir = QCoreApplication::applicationDirPath() + "/assets/sounds/";
    if (QFile::exists(sounds_dir + base_name + ".wav")) {
        return QUrl::fromLocalFile(sounds_dir + base_name + ".wav");
    }
    return QUrl::fromLocalFile(sounds_dir + base_name + ".ogg");
}

inline void sound_check_output_device() {
    sound_manager_t &mgr = get_sound_manager();
    if (!mgr.initialized) return;

    QAudioDevice device;
    {
        QMutexLocker lk(&media_devices_mutex());
        if (!mgr.preferred_device_id.isEmpty()) {
            for (const QAudioDevice &d : QMediaDevices::audioOutputs()) {
                if (d.id() == mgr.preferred_device_id) {
                    device = d;
                    break;
                }
            }
        }
        if (device.isNull()) {
            device = QMediaDevices::defaultAudioOutput();
        }
    }
    if (device.isNull()) {
        mgr.current_device_id.clear();
        return;
    }

    if (mgr.current_device_id == device.id()) return;
    mgr.current_device_id = device.id();

    mgr.sfx_join.setAudioDevice(device);
    mgr.sfx_leave.setAudioDevice(device);
    mgr.sfx_poke.setAudioDevice(device);
    for (int i = 0; i < 3; ++i) {
        mgr.sfx_msg[i].setAudioDevice(device);
    }
}

inline void sound_set_preferred_device_id(const QByteArray &device_id) {
    sound_run_on_main_thread([device_id]() {
        sound_manager_t &mgr = get_sound_manager();
        mgr.preferred_device_id = device_id;
        sound_check_output_device();
    });
}

inline void sound_init() {
    sound_manager_t &mgr = get_sound_manager();
    if (mgr.initialized) return;

    mgr.initialized = true;
    sound_check_output_device();

    mgr.sfx_join.setSource(sound_file_url("voice_join"));
    mgr.sfx_leave.setSource(sound_file_url("voice_leave"));
    mgr.sfx_poke.setSource(sound_file_url("poke"));

    for (int i = 0; i < 3; ++i) {
        mgr.sfx_msg[i].setSource(sound_file_url("message"));
    }

    float vol = qBound(0.0f, (float)config.sfx_volume / 100.0f, 1.0f);
    mgr.sfx_join.setVolume(vol);
    mgr.sfx_leave.setVolume(vol);
    mgr.sfx_poke.setVolume(vol);
    for (int i = 0; i < 3; ++i) {
        mgr.sfx_msg[i].setVolume(vol);
    }
}

inline void sound_update_volume(int vol_percent) {
    sound_manager_t &mgr = get_sound_manager();
    if (!mgr.initialized) sound_init();
    float vol = qBound(0.0f, (float)vol_percent / 100.0f, 1.0f);
    mgr.sfx_join.setVolume(vol);
    mgr.sfx_leave.setVolume(vol);
    mgr.sfx_poke.setVolume(vol);
    for (int i = 0; i < 3; ++i) {
        mgr.sfx_msg[i].setVolume(vol);
    }
}

inline void sound_play_voice_join() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        if (mgr.current_device_id.isEmpty()) return;
        if (mgr.sfx_join.isPlaying()) return;
        mgr.sfx_join.play();
    });
}

inline void sound_play_voice_leave() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        if (mgr.current_device_id.isEmpty()) return;
        if (mgr.sfx_leave.isPlaying()) return;
        mgr.sfx_leave.play();
    });
}

inline void sound_play_poke() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        if (mgr.current_device_id.isEmpty()) return;
        if (mgr.sfx_poke.isPlaying()) return;
        mgr.sfx_poke.play();
    });
}

inline void sound_play_message() {
    sound_run_on_main_thread([]() {
        if (!config.sfx_enabled) return;
        sound_manager_t &mgr = get_sound_manager();
        if (!mgr.initialized) sound_init();
        if (mgr.current_device_id.isEmpty()) return;
        mgr.sfx_msg[mgr.msg_index].play();
        mgr.msg_index = (mgr.msg_index + 1) % 3;
    });
}

#endif // Q_OS_LINUX

#endif // SOUND_H
