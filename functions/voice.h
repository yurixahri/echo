#ifndef CLIENT_VOICE_H
#define CLIENT_VOICE_H

#include <QUdpSocket>
#include <QAbstractSocket>
#include <QHostAddress>
#include <QHostInfo>
#include <QtEndian>
#include <QtMath>
#include <QAudioSource>
#include <QAudioSink>
#include <QAudioFormat>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QNetworkDatagram>
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <QThread>
#include <QMetaObject>
#include <QCoreApplication>
#include <QDebug>
#include <opus/opus.h>
#include <functional>
#include <utility>
#include <cstring>
#include <cmath>
#include "common/types.h"
#include "utils/asn1_parser.h"
#include "utils/config.h"
#include "utils/udp_crypto.h"
#include "functions/room.h"
#include "functions/sound.h"

struct voice_stream_target_t {
    QMutex mutex;
    bool active = false;
    uint64_t user_id = 0;
    uint64_t room_id = 0;
    QHostAddress address;
    quint16 port = 0;
    uint32_t tx_seq = 0;
};

inline voice_stream_target_t voice_stream_target;
inline std::function<void(uint64_t streamer_id, const QByteArray &payload)> on_stream_video_datagram = nullptr;
inline std::function<void(uint64_t streamer_id, const QByteArray &payload)> on_stream_audio_datagram = nullptr;
inline std::function<void(uint64_t requester_id)> on_stream_keyframe_requested = nullptr;
constexpr int STREAM_MAX_UDP_PAYLOAD = 1400;

// Real-time 48kHz Mono Noise Suppressor (85Hz 2nd-order HPF + 512-pt STFT Wiener spectral subtraction)
struct voice_noise_suppressor_t {
    static constexpr int N = 512;
    static constexpr int HOP = 256;
    static constexpr int BINS = N / 2 + 1;

    // 85 Hz Butterworth 2nd-order high-pass filter @ 48 kHz
    double hp_x1 = 0.0, hp_x2 = 0.0, hp_y1 = 0.0, hp_y2 = 0.0;
    double hp_b0 = 0.99216, hp_b1 = -1.98432, hp_b2 = 0.99216;
    double hp_a1 = -1.98426, hp_a2 = 0.98438;

    float win[N]{};
    float in_fifo[N]{};
    float out_overlap[HOP]{};
    float out_fifo[N + HOP]{};
    int in_pos = 0;
    int out_avail = 0;

    float noise_psd[BINS]{};
    float prev_gain[BINS]{};
    int init_frames = 0;
    bool initialized = false;

    voice_noise_suppressor_t() {
        constexpr double kPi = 3.14159265358979323846;
        for (int i = 0; i < N; ++i) {
            win[i] = static_cast<float>(std::sin(kPi * i / static_cast<double>(N))); // sqrt-Hann (COLA for 50% overlap)
        }
        reset();
    }

    void reset() {
        hp_x1 = hp_x2 = hp_y1 = hp_y2 = 0.0;
        std::memset(in_fifo, 0, sizeof(in_fifo));
        std::memset(out_overlap, 0, sizeof(out_overlap));
        std::memset(out_fifo, 0, sizeof(out_fifo));
        for (int k = 0; k < BINS; ++k) {
            noise_psd[k] = 1e-6f;
            prev_gain[k] = 1.0f;
        }
        in_pos = 0;
        out_avail = 0;
        init_frames = 0;
        initialized = false;
    }

    static void fft512(float *re, float *im, bool inverse) {
        // Bit-reversal permutation
        for (int i = 1, j = 0; i < N; ++i) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        constexpr double kPi = 3.14159265358979323846;
        for (int len = 2; len <= N; len <<= 1) {
            double ang = (inverse ? 2.0 : -2.0) * kPi / static_cast<double>(len);
            float wlen_r = static_cast<float>(std::cos(ang));
            float wlen_i = static_cast<float>(std::sin(ang));
            for (int i = 0; i < N; i += len) {
                float wr = 1.0f, wi = 0.0f;
                int half = len >> 1;
                for (int j = 0; j < half; ++j) {
                    float ur = re[i + j];
                    float ui = im[i + j];
                    float vr = re[i + j + half] * wr - im[i + j + half] * wi;
                    float vi = re[i + j + half] * wi + im[i + j + half] * wr;
                    re[i + j] = ur + vr;
                    im[i + j] = ui + vi;
                    re[i + j + half] = ur - vr;
                    im[i + j + half] = ui - vi;
                    float nwr = wr * wlen_r - wi * wlen_i;
                    wi = wr * wlen_i + wi * wlen_r;
                    wr = nwr;
                }
            }
        }
        if (inverse) {
            constexpr float inv_n = 1.0f / static_cast<float>(N);
            for (int i = 0; i < N; ++i) {
                re[i] *= inv_n;
                im[i] *= inv_n;
            }
        }
    }

    void process_hop(int level_pct) {
        float re[N], im[N];
        for (int i = 0; i < N; ++i) {
            re[i] = in_fifo[i] * win[i];
            im[i] = 0.0f;
        }
        fft512(re, im, false);

        float s = qBound(1, level_pct, 100) / 100.0f;
        float oversub = 0.8f + 2.4f * s;         // 0.8 .. 3.2
        float gain_floor = 0.35f - 0.31f * s;    // 0.35 (-9 dB) .. 0.04 (-28 dB)

        // Compute frame energy vs noise floor to gate noise adaptation during speech
        float total_p = 0.0f, total_n = 0.0f;
        float psd[BINS];
        for (int k = 0; k < BINS; ++k) {
            psd[k] = re[k] * re[k] + im[k] * im[k];
            total_p += psd[k];
            total_n += noise_psd[k];
        }

        if (!initialized) {
            init_frames++;
            float alpha = 1.0f / static_cast<float>(init_frames);
            for (int k = 0; k < BINS; ++k) {
                noise_psd[k] = (1.0f - alpha) * noise_psd[k] + alpha * psd[k];
            }
            if (init_frames >= 12) initialized = true;
        } else {
            bool likely_speech = (total_p > total_n * 2.5f);
            for (int k = 0; k < BINS; ++k) {
                if (psd[k] < noise_psd[k]) {
                    // Track downward quickly so noise estimate adapts when background quiets
                    noise_psd[k] = 0.90f * noise_psd[k] + 0.10f * psd[k];
                } else if (!likely_speech) {
                    // Track upward slowly during silence / steady background noise
                    noise_psd[k] = 0.985f * noise_psd[k] + 0.015f * psd[k];
                }
            }
        }

        for (int k = 0; k < BINS; ++k) {
            float p = psd[k] + 1e-12f;
            float n = noise_psd[k] * oversub;
            float g = (p > n) ? (1.0f - n / p) : 0.0f;
            if (g < gain_floor) g = gain_floor;
            // Smooth gain over time to avoid metallic / musical noise
            float smooth_g = 0.65f * prev_gain[k] + 0.35f * g;
            prev_gain[k] = smooth_g;

            re[k] *= smooth_g;
            im[k] *= smooth_g;
            if (k > 0 && k < N / 2) {
                re[N - k] = re[k];
                im[N - k] = -im[k];
            }
        }

        fft512(re, im, true);

        for (int i = 0; i < HOP; ++i) {
            float sample = re[i] * win[i] + out_overlap[i];
            out_overlap[i] = re[i + HOP] * win[i + HOP];
            if (out_avail < N + HOP) {
                out_fifo[out_avail++] = sample;
            }
        }
    }

    void process(opus_int16 *pcm, int count, int level_pct) {
        for (int i = 0; i < count; ++i) {
            double x = static_cast<double>(pcm[i]) / 32768.0;
            double y = hp_b0 * x + hp_b1 * hp_x1 + hp_b2 * hp_x2 - hp_a1 * hp_y1 - hp_a2 * hp_y2;
            hp_x2 = hp_x1; hp_x1 = x;
            hp_y2 = hp_y1; hp_y1 = y;

            in_fifo[HOP + in_pos] = static_cast<float>(y);
            in_pos++;
            if (in_pos == HOP) {
                process_hop(level_pct);
                std::memmove(in_fifo, in_fifo + HOP, sizeof(float) * HOP);
                in_pos = 0;
            }
        }

        if (out_avail >= count) {
            for (int i = 0; i < count; ++i) {
                int s = static_cast<int>(std::lround(out_fifo[i] * 32768.0f));
                pcm[i] = static_cast<opus_int16>(qBound(-32768, s, 32767));
            }
            out_avail -= count;
            if (out_avail > 0) {
                std::memmove(out_fifo, out_fifo + count, sizeof(float) * static_cast<size_t>(out_avail));
            }
        }
    }
};

struct voice_client_t {
    QAudioSource *audio_source = nullptr;
    QIODevice *input_stream = nullptr;
    QAudioSink *audio_sink = nullptr;
    QIODevice *output_stream = nullptr;
    QTimer *playback_timer = nullptr;
    QTimer *ping_timer = nullptr;
    OpusEncoder *encoder = nullptr;
    int bitrate_kbps = 40;
    int input_volume = 100;
    int output_volume = 100;
    bool vad_enabled = false;
    int vad_threshold_db = -40;
    bool noise_suppression_enabled = false;
    int noise_suppression_level = 50;
    voice_noise_suppressor_t noise_suppressor;

    uint64_t current_room_id = 0;
    uint64_t user_id = 0;
    QString current_room_name;
    bool is_mute = false;
    bool is_deaf = false;
    uint32_t tx_seq = 0;
    QString server_host;
    QHostAddress server_address;
    quint16 server_port = 5555;
    uint64_t start_generation = 0;
    bool udp_ready = false;
    QByteArray input_device_id;
    QByteArray output_device_id;
    QByteArray current_active_input_device_id;
    QByteArray current_active_output_device_id;
    QByteArray pending_pcm;
    struct audio_peer_t {
        QByteArray pcm;
        QQueue<QByteArray> encoded_packets;
        qint64 last_packet_at = 0;
        qint64 last_voice_activity_at = 0;
        OpusDecoder *decoder = nullptr;
        bool playback_started = false;
    };
    QMap<uint64_t, audio_peer_t> incoming_audio;
    QSet<uint64_t> active_speakers;
    qint64 last_local_voice_activity_at = 0;
};

inline voice_client_t voice_client;

struct voice_ui_state_t {
    uint64_t current_room_id = 0;
    QString current_room_name;
    bool is_mute = false;
    bool is_deaf = false;
    int bitrate_kbps = 40;
    int input_volume = 100;
    int output_volume = 100;
    bool vad_enabled = false;
    int vad_threshold_db = -40;
    bool noise_suppression_enabled = false;
    int noise_suppression_level = 50;
    QByteArray input_device_id;
    QByteArray output_device_id;
    QByteArray current_active_input_device_id;
    QByteArray current_active_output_device_id;
    QSet<uint64_t> active_speakers;
};

inline voice_ui_state_t voice_ui_state;

struct voice_udp_crypto_t {
    QMutex mutex;
    bool enabled = false;
    uint64_t room_id = 0;
    QByteArray current_key;
    QByteArray prev_key;
    qint64 prev_key_expires_ms = 0;
    uint64_t tx_nonce = 0;
};
inline voice_udp_crypto_t voice_udp_crypto;

inline void voice_set_room_udp_key(uint64_t room_id, const QByteArray &key, bool ssl_enabled) {
    QMutexLocker lk(&voice_udp_crypto.mutex);
    if (ssl_enabled && room_id > 0 && key.size() == UDP_CRYPTO_KEY_SIZE) {
        if (voice_udp_crypto.room_id == room_id &&
            voice_udp_crypto.current_key.size() == UDP_CRYPTO_KEY_SIZE &&
            voice_udp_crypto.current_key != key) {
            // Key rotation: keep old key for 3s grace window for in-flight UDP packets
            voice_udp_crypto.prev_key = voice_udp_crypto.current_key;
            voice_udp_crypto.prev_key_expires_ms = QDateTime::currentMSecsSinceEpoch() + 3000;
        } else if (voice_udp_crypto.room_id != room_id) {
            voice_udp_crypto.prev_key.clear();
            voice_udp_crypto.prev_key_expires_ms = 0;
        }
        voice_udp_crypto.room_id = room_id;
        voice_udp_crypto.current_key = key;
        voice_udp_crypto.tx_nonce = 0;
        voice_udp_crypto.enabled = true;
    } else {
        voice_udp_crypto.room_id = 0;
        voice_udp_crypto.current_key.clear();
        voice_udp_crypto.prev_key.clear();
        voice_udp_crypto.prev_key_expires_ms = 0;
        voice_udp_crypto.tx_nonce = 0;
        voice_udp_crypto.enabled = false;
    }
}

inline void voice_clear_session_udp_key() {
    QMutexLocker lk(&voice_udp_crypto.mutex);
    voice_udp_crypto.room_id = 0;
    voice_udp_crypto.current_key.clear();
    voice_udp_crypto.prev_key.clear();
    voice_udp_crypto.prev_key_expires_ms = 0;
    voice_udp_crypto.tx_nonce = 0;
    voice_udp_crypto.enabled = false;
}

inline QByteArray voice_pack_udp_datagram(const voice_packet_header_t &plain_hdr, const QByteArray &payload) {
    bool enc = false;
    QByteArray key;
    uint64_t ctr = 0;
    {
        QMutexLocker lk(&voice_udp_crypto.mutex);
        if (voice_udp_crypto.enabled &&
            voice_udp_crypto.room_id == plain_hdr.room_id &&
            voice_udp_crypto.current_key.size() == UDP_CRYPTO_KEY_SIZE) {
            enc = true;
            key = voice_udp_crypto.current_key;
            ctr = ++voice_udp_crypto.tx_nonce;
        }
    }
    if (enc) {
        return udp_seal_packet(plain_hdr, payload, key, ctr);
    }
    QByteArray packet;
    packet.reserve(static_cast<int>(sizeof(voice_packet_header_t)) + payload.size());
    packet.append(reinterpret_cast<const char*>(&plain_hdr), sizeof(voice_packet_header_t));
    if (!payload.isEmpty()) {
        packet.append(payload);
    }
    return packet;
}

inline int voice_get_user_volume(uint64_t user_id) {
    if (client.server.user_volumes.contains(user_id)) {
        return client.server.user_volumes.value(user_id, 100);
    }
    QReadLocker lock(&config.lock);
    for (const server_t &s : config.server_list) {
        if (s.address == client.server.address) {
            return s.user_volumes.value(user_id, 100);
        }
    }
    return 100;
}
inline void voice_set_user_volume(uint64_t user_id, int vol) {
    int bounded = qBound(0, vol, 200);
    client.server.user_volumes[user_id] = bounded;
    {
        QWriteLocker lock(&config.lock);
        for (server_t &s : config.server_list) {
            if (s.address == client.server.address) {
                s.user_volumes[user_id] = bounded;
                break;
            }
        }
    }
    write_config_async();
}

inline std::function<void(int level_0_to_100, double db)> on_voice_mic_test_level = nullptr;
inline bool voice_mic_test_active = false;

struct voice_worker_t {
    QThread thread;
    QObject *context = nullptr;

    voice_worker_t() {
        thread.setObjectName("VoiceWorker");
        context = new QObject();
        context->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
        thread.start();
        thread.setPriority(QThread::HighPriority);
    }

    ~voice_worker_t() {
        thread.quit();
        thread.wait();
    }
};

inline voice_worker_t &voice_worker() {
    static voice_worker_t worker;
    return worker;
}

inline bool voice_post(std::function<void()> task) {
    QObject *context = voice_worker().context;
    bool queued = QMetaObject::invokeMethod(
        context, std::move(task), Qt::QueuedConnection);
    if (!queued) qWarning() << "Could not queue voice task.";
    return queued;
}

struct voice_udp_worker_t {
    QThread thread;
    QObject *context = nullptr;
    QUdpSocket *socket = nullptr;
    QMutex incoming_mutex;
    QQueue<QPair<QByteArray, uint64_t>> incoming_datagrams;
    bool incoming_drain_scheduled = false;

    voice_udp_worker_t() {
        thread.setObjectName("VoiceUdpWorker");
        context = new QObject();
        context->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, context, &QObject::deleteLater);
        thread.start();
    }

    ~voice_udp_worker_t() {
        if (thread.isRunning() && context) {
            QMetaObject::invokeMethod(context, [this]() {
                if (socket) {
                    socket->close();
                    delete socket;
                    socket = nullptr;
                }
            }, Qt::BlockingQueuedConnection);
            thread.quit();
            thread.wait();
        }
        context = nullptr;
    }
};

inline voice_udp_worker_t &voice_udp_worker() {
    static voice_udp_worker_t worker;
    return worker;
}

inline std::function<void(bool active, uint64_t room_id, const QString &room_name)> on_voice_state_changed = nullptr;
inline std::function<void(const QSet<uint64_t> &user_ids)> on_active_voice_speakers_changed = nullptr;
constexpr int VOICE_MAX_AUDIO_PAYLOAD = 1200;
constexpr int VOICE_AUDIO_SAMPLE_RATE = 48000;
constexpr int VOICE_AUDIO_FRAME_DURATION_MS = 10;
constexpr int VOICE_AUDIO_FRAME_SAMPLES =
    VOICE_AUDIO_SAMPLE_RATE * VOICE_AUDIO_FRAME_DURATION_MS / 1000;
constexpr int VOICE_AUDIO_FRAME_SIZE = VOICE_AUDIO_FRAME_SAMPLES * 2;
constexpr int VOICE_AUDIO_BUFFER_SIZE = VOICE_AUDIO_FRAME_SIZE * 20;

inline void voice_handle_datagram(const QByteArray &data, uint64_t generation);
inline void voice_udp_drain_pending();
inline void voice_stop_channel_impl(bool notify_server);
inline void voice_fail_start_channel(
    uint64_t room_id, uint64_t start_generation, const QString &error);

inline bool voice_udp_open(uint64_t generation, QString &error) {
    voice_udp_worker_t &worker = voice_udp_worker();
    bool opened = false;
    bool invoked = QMetaObject::invokeMethod(
        worker.context, [&worker, generation, &error, &opened]() {
            if (worker.socket) {
                QUdpSocket *old_sock = worker.socket;
                worker.socket = nullptr;
                old_sock->disconnect();
                old_sock->close();
                old_sock->deleteLater();
            }

            auto *socket = new QUdpSocket(worker.context);
            if (!socket->bind(QHostAddress::Any, 0)) {
                error = socket->errorString();
                delete socket;
                return;
            }
            // Must be set AFTER bind() so the native OS socket descriptor exists!
            socket->setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 4 * 1024 * 1024);
            socket->setSocketOption(QAbstractSocket::SendBufferSizeSocketOption, 4 * 1024 * 1024);

            worker.socket = socket;
            QObject::connect(socket, &QUdpSocket::readyRead, socket,
                [socket, generation, &worker]() {
                    while (socket->hasPendingDatagrams()) {
                        QByteArray data = socket->receiveDatagram().data();

                        bool crypto_on = false;
                        QByteArray cur_key, prv_key;
                        qint64 prv_exp = 0;
                        {
                            QMutexLocker clk(&voice_udp_crypto.mutex);
                            crypto_on = voice_udp_crypto.enabled;
                            if (crypto_on) {
                                cur_key = voice_udp_crypto.current_key;
                                prv_key = voice_udp_crypto.prev_key;
                                prv_exp = voice_udp_crypto.prev_key_expires_ms;
                            }
                        }
                        if (crypto_on) {
                            voice_packet_header_t plain_hdr;
                            QByteArray plain_payload;
                            bool ok = udp_open_packet(data, cur_key, plain_hdr, plain_payload);
                            if (!ok && prv_key.size() == UDP_CRYPTO_KEY_SIZE &&
                                QDateTime::currentMSecsSinceEpoch() <= prv_exp) {
                                ok = udp_open_packet(data, prv_key, plain_hdr, plain_payload);
                            }
                            if (!ok) {
                                continue;
                            }
                            QByteArray plain_pkt;
                            plain_pkt.reserve(static_cast<int>(sizeof(voice_packet_header_t)) + plain_payload.size());
                            plain_pkt.append(reinterpret_cast<const char*>(&plain_hdr), sizeof(voice_packet_header_t));
                            if (!plain_payload.isEmpty()) plain_pkt.append(plain_payload);
                            data = std::move(plain_pkt);
                        }

                        // Demux tagged stream packets directly so video bursts never crowd voice audio
                        if (data.size() >= static_cast<int>(sizeof(voice_packet_header_t))) {
                            voice_packet_header_t hdr;
                            std::memcpy(&hdr, data.constData(), sizeof(hdr));
                            if (hdr.magic == 0x4543484F &&
                                (hdr.packet_type == STREAM_VIDEO_DATA ||
                                 hdr.packet_type == STREAM_AUDIO_DATA ||
                                 hdr.packet_type == STREAM_KEYFRAME_REQ)) {
                                int payload_size = data.size() - static_cast<int>(sizeof(voice_packet_header_t));
                                uint64_t active_room = 0;
                                {
                                    QMutexLocker lk(&voice_stream_target.mutex);
                                    if (voice_stream_target.active) active_room = voice_stream_target.room_id;
                                }
                                if (active_room > 0 && hdr.room_id == active_room && hdr.payload_size == payload_size) {
                                    if (hdr.packet_type == STREAM_VIDEO_DATA && on_stream_video_datagram) {
                                        on_stream_video_datagram(hdr.user_id, data.mid(sizeof(voice_packet_header_t)));
                                    } else if (hdr.packet_type == STREAM_AUDIO_DATA && on_stream_audio_datagram) {
                                        on_stream_audio_datagram(hdr.user_id, data.mid(sizeof(voice_packet_header_t)));
                                    } else if (hdr.packet_type == STREAM_KEYFRAME_REQ && on_stream_keyframe_requested) {
                                        on_stream_keyframe_requested(hdr.user_id);
                                    }
                                }
                                continue;
                            }
                        }

                        bool schedule_drain = false;
                        {
                            QMutexLocker locker(&worker.incoming_mutex);
                            constexpr int max_pending_datagrams = 32;
                            while (worker.incoming_datagrams.size() >=
                                   max_pending_datagrams) {
                                worker.incoming_datagrams.dequeue();
                            }
                            worker.incoming_datagrams.enqueue(
                                qMakePair(data, generation));
                            if (!worker.incoming_drain_scheduled) {
                                worker.incoming_drain_scheduled = true;
                                schedule_drain = true;
                            }
                        }
                        if (schedule_drain &&
                            !voice_post([]() { voice_udp_drain_pending(); })) {
                            QMutexLocker locker(&worker.incoming_mutex);
                            worker.incoming_drain_scheduled = false;
                            qWarning() << "Could not queue voice datagram processing.";
                        }
                    }
                });
            opened = true;
        }, Qt::BlockingQueuedConnection);

    if (!invoked && error.isEmpty()) {
        error = "Could not initialize voice UDP worker.";
    }
    return invoked && opened;
}

inline void voice_udp_drain_pending() {
    voice_udp_worker_t &worker = voice_udp_worker();
    while (true) {
        QList<QPair<QByteArray, uint64_t>> batch;
        {
            QMutexLocker locker(&worker.incoming_mutex);
            constexpr int datagrams_per_batch = 16;
            while (!worker.incoming_datagrams.isEmpty() &&
                   batch.size() < datagrams_per_batch) {
                batch.append(worker.incoming_datagrams.dequeue());
            }
            if (batch.isEmpty()) {
                worker.incoming_drain_scheduled = false;
                return;
            }
        }
        for (const auto &datagram : batch) {
            voice_handle_datagram(datagram.first, datagram.second);
        }
    }
}

inline void voice_udp_send_packet(const QByteArray &packet,
                                  const QHostAddress &address,
                                  quint16 port) {
    voice_udp_worker_t &worker = voice_udp_worker();
    bool queued = QMetaObject::invokeMethod(
        worker.context, [&worker, packet, address, port]() {
            if (!worker.socket ||
                worker.socket->state() != QAbstractSocket::BoundState) {
                return;
            }
            qint64 written = worker.socket->writeDatagram(packet, address, port);
            if (written != packet.size()) {
                qWarning() << "Voice UDP send failed:"
                           << worker.socket->errorString();
            }
        }, Qt::QueuedConnection);
    if (!queued) qWarning() << "Could not queue voice UDP packet.";
}

inline void voice_udp_close() {
    voice_udp_worker_t &worker = voice_udp_worker();
    if (!worker.thread.isRunning()) return;
    bool invoked = QMetaObject::invokeMethod(
        worker.context, [&worker]() {
            if (!worker.socket) return;
            QUdpSocket *old_sock = worker.socket;
            worker.socket = nullptr;
            old_sock->disconnect();
            old_sock->close();
            old_sock->deleteLater();
        }, Qt::BlockingQueuedConnection);
    if (!invoked) qWarning() << "Could not close voice UDP socket.";
}

inline void voice_udp_shutdown() {
    voice_udp_close();
    voice_udp_worker_t &worker = voice_udp_worker();
    if (!worker.thread.isRunning()) return;
    worker.thread.quit();
    worker.thread.wait();
    worker.context = nullptr;
}

inline void voice_send_packet(uint8_t packet_type, const QByteArray &payload = QByteArray());
inline void voice_clear_incoming_audio();
inline void voice_start_channel_impl(
    uint64_t room_id, const QString &room_name, const QString &server_entry,
    uint64_t user_id);

inline void voice_emit_state_changed(bool active, uint64_t room_id, const QString &room_name) {
    bool is_mute = voice_client.is_mute;
    bool is_deaf = voice_client.is_deaf;
    QCoreApplication *app = QCoreApplication::instance();
    if (!app || !QMetaObject::invokeMethod(
            app, [active, room_id, room_name, is_mute, is_deaf]() {
                voice_ui_state.current_room_id = room_id;
                voice_ui_state.current_room_name = room_name;
                voice_ui_state.is_mute = is_mute;
                voice_ui_state.is_deaf = is_deaf;
                if (on_voice_state_changed) {
                    on_voice_state_changed(active, room_id, room_name);
                }
            }, Qt::QueuedConnection)) {
        qWarning() << "Could not queue voice state update.";
    }
}

inline void voice_emit_active_speakers(const QSet<uint64_t> &user_ids) {
    QCoreApplication *app = QCoreApplication::instance();
    if (!app || !QMetaObject::invokeMethod(
            app, [user_ids]() {
                voice_ui_state.active_speakers = user_ids;
                if (on_active_voice_speakers_changed) {
                    on_active_voice_speakers_changed(user_ids);
                }
            }, Qt::QueuedConnection)) {
        qWarning() << "Could not queue voice speaker update.";
    }
}

inline void voice_request_leave_room(uint64_t room_id) {
    QCoreApplication *app = QCoreApplication::instance();
    if (!app || !QMetaObject::invokeMethod(
            app, [room_id]() { user_leave_room(room_id, 1); },
            Qt::QueuedConnection)) {
        qWarning() << "Could not queue voice room leave request.";
    }
}

inline void voice_codec_initialize(int bitrate_kbps) {
    if (voice_client.encoder) {
        opus_encoder_destroy(voice_client.encoder);
        voice_client.encoder = nullptr;
    }

    int opus_error = OPUS_OK;
    voice_client.encoder = opus_encoder_create(
        VOICE_AUDIO_SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP, &opus_error);
    if (!voice_client.encoder || opus_error != OPUS_OK) {
        qWarning() << "Could not create Opus encoder:" << opus_strerror(opus_error);
        voice_client.encoder = nullptr;
        return;
    }

    int ctl_error = opus_encoder_ctl(
        voice_client.encoder, OPUS_SET_BITRATE(bitrate_kbps * 1000));
    if (ctl_error == OPUS_OK) ctl_error = opus_encoder_ctl(voice_client.encoder, OPUS_SET_COMPLEXITY(5));
    if (ctl_error == OPUS_OK) ctl_error = opus_encoder_ctl(voice_client.encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    if (ctl_error == OPUS_OK) ctl_error = opus_encoder_ctl(voice_client.encoder, OPUS_SET_INBAND_FEC(1));
    if (ctl_error == OPUS_OK) ctl_error = opus_encoder_ctl(voice_client.encoder, OPUS_SET_PACKET_LOSS_PERC(10));
    if (ctl_error != OPUS_OK) {
        qWarning() << "Could not configure Opus encoder:" << opus_strerror(ctl_error);
        opus_encoder_destroy(voice_client.encoder);
        voice_client.encoder = nullptr;
    }
}

inline void voice_update_local_speaker(bool voice_activity_detected, qint64 now) {
    uint64_t user_id = voice_client.user_id;
    if (user_id == 0) return;

    bool changed = false;
    if (voice_activity_detected && !voice_client.is_mute && voice_client.current_room_id > 0) {
        voice_client.last_local_voice_activity_at = now;
        if (!voice_client.active_speakers.contains(user_id)) {
            voice_client.active_speakers.insert(user_id);
            changed = true;
        }
    } else if (voice_client.is_mute || voice_client.current_room_id == 0 ||
               (voice_client.active_speakers.contains(user_id) &&
                now - voice_client.last_local_voice_activity_at > 250)) {
        voice_client.last_local_voice_activity_at = 0;
        changed = voice_client.active_speakers.remove(user_id) > 0;
    }

    if (changed) voice_emit_active_speakers(voice_client.active_speakers);
}

inline void voice_set_bitrate_impl(int bitrate_kbps, bool persist) {
    voice_client.bitrate_kbps = qBound(16, bitrate_kbps, 128);
    if (voice_client.encoder) {
        int error = opus_encoder_ctl(
            voice_client.encoder, OPUS_SET_BITRATE(voice_client.bitrate_kbps * 1000));
        if (error != OPUS_OK) {
            qWarning() << "Could not update Opus bitrate:" << opus_strerror(error);
        }
    }

    {
        QWriteLocker locker(&config.lock);
        config.voice_bitrate_kbps = voice_client.bitrate_kbps;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [bitrate_kbps = voice_client.bitrate_kbps]() {
            voice_ui_state.bitrate_kbps = bitrate_kbps;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_input_volume(int volume_percent, bool persist = true) {
    voice_client.input_volume = qBound(0, volume_percent, 200);
    {
        QWriteLocker locker(&config.lock);
        config.input_volume = voice_client.input_volume;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [vol = voice_client.input_volume]() {
            voice_ui_state.input_volume = vol;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_output_volume(int volume_percent, bool persist = true) {
    int bounded = qBound(0, volume_percent, 150);
    voice_post([bounded]() {
        voice_client.output_volume = bounded;
        if (voice_client.audio_sink) {
            voice_client.audio_sink->setVolume(bounded / 100.0);
        }
    });
    {
        QWriteLocker locker(&config.lock);
        config.output_volume = bounded;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [bounded]() {
            voice_ui_state.output_volume = bounded;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_vad_enabled(bool enabled, bool persist = true) {
    voice_client.vad_enabled = enabled;
    {
        QWriteLocker locker(&config.lock);
        config.vad_enabled = enabled;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [enabled]() {
            voice_ui_state.vad_enabled = enabled;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_vad_threshold(int threshold_db, bool persist = true) {
    voice_client.vad_threshold_db = qBound(-80, threshold_db, -10);
    {
        QWriteLocker locker(&config.lock);
        config.vad_threshold_db = voice_client.vad_threshold_db;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [thresh = voice_client.vad_threshold_db]() {
            voice_ui_state.vad_threshold_db = thresh;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_noise_suppression_enabled(bool enabled, bool persist = true) {
    voice_post([enabled]() {
        voice_client.noise_suppression_enabled = enabled;
        if (enabled) {
            voice_client.noise_suppressor.reset();
        }
    });
    {
        QWriteLocker locker(&config.lock);
        config.noise_suppression_enabled = enabled;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [enabled]() {
            voice_ui_state.noise_suppression_enabled = enabled;
        }, Qt::QueuedConnection);
    }
}

inline void voice_set_noise_suppression_level(int level, bool persist = true) {
    int bounded = qBound(1, level, 100);
    voice_post([bounded]() {
        voice_client.noise_suppression_level = bounded;
    });
    {
        QWriteLocker locker(&config.lock);
        config.noise_suppression_level = bounded;
    }
    if (persist) {
        write_config_async();
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (app) {
        QMetaObject::invokeMethod(app, [bounded]() {
            voice_ui_state.noise_suppression_level = bounded;
        }, Qt::QueuedConnection);
    }
}

inline QAudioFormat voice_audio_format() {
    QAudioFormat format;
    format.setSampleRate(VOICE_AUDIO_SAMPLE_RATE);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    return format;
}

inline void voice_start_audio_input();
inline void voice_start_audio_output();
inline void voice_handle_input_device_error();
inline void voice_handle_output_device_error();
inline void voice_check_input_device();
inline void voice_check_output_device();
inline void voice_on_audio_inputs_changed();
inline void voice_on_audio_outputs_changed();

inline QAudioDevice voice_input_device() {
    QMutexLocker lk(&media_devices_mutex());
    if (voice_client.input_device_id.isEmpty()) {
        return QMediaDevices::defaultAudioInput();
    }

    for (const QAudioDevice &device : QMediaDevices::audioInputs()) {
        if (device.id() == voice_client.input_device_id) return device;
    }

    qWarning() << "Selected microphone is unavailable; using the default input device.";
    voice_client.input_device_id.clear();
    return QMediaDevices::defaultAudioInput();
}

inline QAudioDevice voice_output_device() {
    QMutexLocker lk(&media_devices_mutex());
    if (voice_client.output_device_id.isEmpty()) {
        return QMediaDevices::defaultAudioOutput();
    }

    for (const QAudioDevice &device : QMediaDevices::audioOutputs()) {
        if (device.id() == voice_client.output_device_id) return device;
    }

    qWarning() << "Selected playback device is unavailable; using the default output device.";
    voice_client.output_device_id.clear();
    return QMediaDevices::defaultAudioOutput();
}

inline void voice_handle_output_device_error() {
    static bool in_error_handling = false;
    if (in_error_handling) return;
    in_error_handling = true;

    if (voice_client.audio_sink) {
        QAudioSink *old_sink = voice_client.audio_sink;
        voice_client.audio_sink = nullptr;
        voice_client.output_stream = nullptr;
        old_sink->disconnect();
        old_sink->reset();
        old_sink->deleteLater();
    }
    voice_client.output_stream = nullptr;
    voice_client.current_active_output_device_id.clear();

    if (voice_client.current_room_id > 0 || voice_mic_test_active) {
        QAudioDevice fallback = voice_output_device();
        if (!fallback.isNull()) {
            voice_start_audio_output();
        }
    }

    in_error_handling = false;
}

inline void voice_check_output_device() {
    if (voice_client.current_room_id == 0 && !voice_mic_test_active) {
        return;
    }

    QAudioDevice target_device = voice_output_device();
    if (target_device.isNull()) {
        if (voice_client.audio_sink) {
            voice_handle_output_device_error();
        }
        return;
    }

    if (voice_client.audio_sink == nullptr ||
        voice_client.output_stream == nullptr ||
        voice_client.audio_sink->error() != QAudio::NoError ||
        voice_client.audio_sink->state() == QAudio::StoppedState ||
        voice_client.current_active_output_device_id != target_device.id()) {
        voice_start_audio_output();
    }
}

inline void voice_handle_input_device_error() {
    static bool in_error_handling = false;
    if (in_error_handling) return;
    in_error_handling = true;

    if (voice_client.audio_source) {
        QAudioSource *old_src = voice_client.audio_source;
        QIODevice *old_io = voice_client.input_stream;
        voice_client.audio_source = nullptr;
        voice_client.input_stream = nullptr;
        if (old_io) old_io->disconnect();
        old_src->disconnect();
        old_src->reset();
        old_src->deleteLater();
    }
    voice_client.input_stream = nullptr;
    voice_client.current_active_input_device_id.clear();
    voice_client.pending_pcm.clear();
    voice_update_local_speaker(false, QDateTime::currentMSecsSinceEpoch());

    if (voice_client.current_room_id > 0 || voice_mic_test_active) {
        QAudioDevice fallback = voice_input_device();
        if (!fallback.isNull()) {
            voice_start_audio_input();
        }
    }

    in_error_handling = false;
}

inline void voice_check_input_device() {
    if (voice_client.current_room_id == 0 && !voice_mic_test_active) {
        return;
    }

    QAudioDevice target_device = voice_input_device();
    if (target_device.isNull()) {
        if (voice_client.audio_source) {
            voice_handle_input_device_error();
        }
        return;
    }

    if (voice_client.audio_source == nullptr ||
        voice_client.input_stream == nullptr ||
        voice_client.audio_source->error() != QAudio::NoError ||
        voice_client.audio_source->state() == QAudio::StoppedState ||
        voice_client.current_active_input_device_id != target_device.id()) {
        voice_start_audio_input();
    }
}

inline void voice_on_audio_outputs_changed() {
    voice_post([]() {
        voice_check_output_device();
    });
}

inline void voice_on_audio_inputs_changed() {
    voice_post([]() {
        voice_check_input_device();
    });
}

inline void voice_start_audio_input() {
    if (voice_client.audio_source) {
        QAudioSource *old_src = voice_client.audio_source;
        QIODevice *old_io = voice_client.input_stream;
        voice_client.audio_source = nullptr;
        voice_client.input_stream = nullptr;
        if (old_io) old_io->disconnect();
        old_src->disconnect();
        old_src->reset();
        old_src->deleteLater();
    }

    QAudioDevice device = voice_input_device();
    QAudioFormat format = voice_audio_format();
    if (device.isNull() || !device.isFormatSupported(format)) {
        voice_client.current_active_input_device_id.clear();
        return;
    }

    voice_codec_initialize(voice_client.bitrate_kbps);

    voice_client.current_active_input_device_id = device.id();
    voice_client.audio_source = new QAudioSource(device, format);
    voice_client.audio_source->setBufferSize(VOICE_AUDIO_BUFFER_SIZE);
    voice_client.input_stream = voice_client.audio_source->start();
    if (!voice_client.input_stream) {
        qWarning() << "Could not start microphone:" << voice_client.audio_source->error();
        delete voice_client.audio_source;
        voice_client.audio_source = nullptr;
        voice_client.current_active_input_device_id.clear();
        return;
    }

    QObject::connect(voice_client.audio_source, &QAudioSource::stateChanged, voice_worker().context, [](QAudio::State state) {
        if (voice_client.audio_source && (state == QAudio::StoppedState || voice_client.audio_source->error() != QAudio::NoError)) {
            if (voice_client.audio_source->error() != QAudio::NoError) {
                qWarning() << "Microphone error, state:" << state << "error:" << voice_client.audio_source->error();
                voice_post([]() { voice_handle_input_device_error(); });
            }
        }
    });
    QObject::connect(voice_client.input_stream, &QIODevice::readyRead, voice_worker().context, []() {
        if (!voice_client.input_stream || !voice_client.audio_source) return;
        if (voice_client.audio_source->error() != QAudio::NoError ||
            voice_client.audio_source->state() == QAudio::StoppedState) {
            voice_post([]() { voice_handle_input_device_error(); });
            return;
        }

        QByteArray captured_audio = voice_client.input_stream->readAll();
        if (captured_audio.isEmpty()) return;
        voice_client.pending_pcm.append(captured_audio);
        if (voice_client.is_mute) {
            voice_client.pending_pcm.clear();
            voice_update_local_speaker(false, QDateTime::currentMSecsSinceEpoch());
            return;
        }

        while (voice_client.pending_pcm.size() >= VOICE_AUDIO_FRAME_SIZE && !voice_client.is_mute) {
            QByteArray pcm_frame = voice_client.pending_pcm.left(VOICE_AUDIO_FRAME_SIZE);
            voice_client.pending_pcm.remove(0, VOICE_AUDIO_FRAME_SIZE);
            if (!voice_client.encoder) continue;

            opus_int16 pcm[VOICE_AUDIO_FRAME_SAMPLES];
            double gain = voice_client.input_volume / 100.0;
            for (int i = 0; i < VOICE_AUDIO_FRAME_SAMPLES; ++i) {
                qint16 val = qFromLittleEndian<qint16>(
                    reinterpret_cast<const uchar *>(pcm_frame.constData() + i * 2));
                if (gain != 1.0) {
                    val = static_cast<qint16>(qBound(-32768, static_cast<int>(val * gain), 32767));
                }
                pcm[i] = val;
            }

            if (voice_client.noise_suppression_enabled) {
                voice_client.noise_suppressor.process(
                    pcm, VOICE_AUDIO_FRAME_SAMPLES, voice_client.noise_suppression_level);
            }

            double sum_sq = 0.0;
            for (int i = 0; i < VOICE_AUDIO_FRAME_SAMPLES; ++i) {
                double v = static_cast<double>(pcm[i]);
                sum_sq += v * v;
            }

            double rms = std::sqrt(sum_sq / (double)VOICE_AUDIO_FRAME_SAMPLES);
            double db = (rms > 1.0) ? 20.0 * std::log10(rms / 32768.0) : -100.0;

            if (voice_mic_test_active) {
                static qint64 last_test_emit_ms = 0;
                qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
                if (now_ms - last_test_emit_ms >= 80) {
                    last_test_emit_ms = now_ms;
                    int level = qBound(0, static_cast<int>((db + 70.0) / 70.0 * 100.0), 100);
                    QCoreApplication *app = QCoreApplication::instance();
                    if (app && on_voice_mic_test_level) {
                        QMetaObject::invokeMethod(app, [level, db]() {
                            if (on_voice_mic_test_level) on_voice_mic_test_level(level, db);
                        }, Qt::QueuedConnection);
                    }
                }

                if (voice_client.output_stream && voice_client.audio_sink &&
                    voice_client.audio_sink->error() == QAudio::NoError &&
                    voice_client.audio_sink->state() != QAudio::StoppedState &&
                    !voice_client.is_deaf) {
                    QByteArray loopback_pcm(VOICE_AUDIO_FRAME_SIZE, Qt::Uninitialized);
                    for (int k = 0; k < VOICE_AUDIO_FRAME_SAMPLES; ++k) {
                        qToLittleEndian<qint16>(pcm[k], reinterpret_cast<uchar *>(loopback_pcm.data() + k * 2));
                    }
                    qint64 written = voice_client.output_stream->write(loopback_pcm);
                    if (written < 0) {
                        voice_handle_output_device_error();
                    }
                }
                continue;
            }

            if (voice_client.current_room_id == 0) {
                continue;
            }

            if (voice_client.vad_enabled) {
                if (db < voice_client.vad_threshold_db) {
                    voice_update_local_speaker(false, QDateTime::currentMSecsSinceEpoch());
                    continue;
                }
            }

            voice_update_local_speaker(true, QDateTime::currentMSecsSinceEpoch());

            unsigned char encoded[VOICE_MAX_AUDIO_PAYLOAD];
            int encoded_size = opus_encode(
                voice_client.encoder, pcm, VOICE_AUDIO_FRAME_SAMPLES,
                encoded, VOICE_MAX_AUDIO_PAYLOAD);
            if (encoded_size < 0) {
                qWarning() << "Opus encoding failed:" << opus_strerror(encoded_size);
                continue;
            }

            voice_send_packet(VOICE_DATA, QByteArray(
                reinterpret_cast<const char *>(encoded), encoded_size));
        }
    });
}

inline void voice_start_audio_output() {
    if (voice_client.audio_sink) {
        QAudioSink *old_sink = voice_client.audio_sink;
        voice_client.audio_sink = nullptr;
        voice_client.output_stream = nullptr;
        old_sink->disconnect();
        old_sink->reset();
        old_sink->deleteLater();
    }

    QAudioDevice device = voice_output_device();
    QAudioFormat format = voice_audio_format();
    if (device.isNull() || !device.isFormatSupported(format)) {
        voice_client.current_active_output_device_id.clear();
        return;
    }

    voice_client.current_active_output_device_id = device.id();
    voice_client.audio_sink = new QAudioSink(device, format);
    voice_client.audio_sink->setBufferSize(VOICE_AUDIO_BUFFER_SIZE);
    voice_client.audio_sink->setVolume(qBound(0.0, voice_client.output_volume / 100.0, 1.5));
    voice_client.output_stream = voice_client.audio_sink->start();
    if (!voice_client.output_stream) {
        qWarning() << "Could not start playback device:" << device.description()
                   << "error:" << voice_client.audio_sink->error();
        delete voice_client.audio_sink;
        voice_client.audio_sink = nullptr;
        voice_client.current_active_output_device_id.clear();
        return;
    }

    QObject::connect(voice_client.audio_sink, &QAudioSink::stateChanged, voice_worker().context, [](QAudio::State state) {
        if (voice_client.audio_sink && (state == QAudio::StoppedState || voice_client.audio_sink->error() != QAudio::NoError)) {
            if (voice_client.audio_sink->error() != QAudio::NoError) {
                qWarning() << "Playback error, state:" << state << "error:" << voice_client.audio_sink->error();
                voice_post([]() { voice_handle_output_device_error(); });
            }
        }
    });
}

inline void voice_play_audio_frame() {
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    voice_update_local_speaker(false, now);

    if (voice_client.audio_sink && voice_client.audio_sink->error() != QAudio::NoError) {
        voice_handle_output_device_error();
    }

    if (voice_mic_test_active) return;

    qint32 mixed_samples[VOICE_AUDIO_FRAME_SIZE / 2] = {};
    bool has_audio = false;
    int active_peers = 0;
    bool speaker_set_changed = false;

    for (auto it = voice_client.incoming_audio.begin(); it != voice_client.incoming_audio.end(); ) {
        if (now - it.value().last_packet_at > 200) {
            if (it.value().decoder) opus_decoder_destroy(it.value().decoder);
            if (voice_client.active_speakers.remove(it.key())) speaker_set_changed = true;
            it = voice_client.incoming_audio.erase(it);
            continue;
        }

        auto &peer = it.value();
        if (!peer.decoder) {
            ++it;
            continue;
        }

        if (voice_client.is_deaf) {
            peer.pcm.clear();
            peer.encoded_packets.clear();
            ++it;
            continue;
        }

        if (!peer.playback_started && peer.encoded_packets.size() < 2) {
            ++it;
            continue;
        }
        peer.playback_started = true;

        if (peer.pcm.size() < VOICE_AUDIO_FRAME_SIZE) {
            opus_int16 decoded[VOICE_AUDIO_FRAME_SAMPLES];
            int decoded_samples;
            if (!peer.encoded_packets.isEmpty()) {
                QByteArray encoded = peer.encoded_packets.dequeue();
                decoded_samples = opus_decode(
                    peer.decoder,
                    reinterpret_cast<const unsigned char *>(encoded.constData()),
                    encoded.size(), decoded, VOICE_AUDIO_FRAME_SAMPLES, 0);
            } else {
                decoded_samples = opus_decode(
                    peer.decoder, nullptr, 0, decoded, VOICE_AUDIO_FRAME_SAMPLES, 0);
            }

            if (decoded_samples < 0) {
                qWarning() << "Opus decoding failed:" << opus_strerror(decoded_samples);
                ++it;
                continue;
            }

            QByteArray decoded_pcm(decoded_samples * 2, Qt::Uninitialized);
            for (int i = 0; i < decoded_samples; ++i) {
                qToLittleEndian<qint16>(
                    decoded[i], reinterpret_cast<uchar *>(decoded_pcm.data() + i * 2));
            }
            peer.pcm.append(decoded_pcm);
        }

        if (peer.pcm.size() >= VOICE_AUDIO_FRAME_SIZE) {
            double u_gain = voice_get_user_volume(it.key()) / 100.0;
            for (int i = 0; i < VOICE_AUDIO_FRAME_SAMPLES; ++i) {
                qint16 sample = qFromLittleEndian<qint16>(
                    reinterpret_cast<const uchar *>(peer.pcm.constData() + i * 2));
                if (u_gain != 1.0) {
                    sample = static_cast<qint16>(qBound(-32768, static_cast<int>(sample * u_gain), 32767));
                }
                mixed_samples[i] += sample;
            }
            peer.pcm.remove(0, VOICE_AUDIO_FRAME_SIZE);
            has_audio = true;
            ++active_peers;
        }
        ++it;
    }

    for (auto it = voice_client.incoming_audio.begin(); it != voice_client.incoming_audio.end(); ++it) {
        if (voice_client.active_speakers.contains(it.key()) &&
            now - it.value().last_voice_activity_at > 250) {
            voice_client.active_speakers.remove(it.key());
            speaker_set_changed = true;
        }
    }
    if (speaker_set_changed) voice_emit_active_speakers(voice_client.active_speakers);

    if (!has_audio || voice_client.is_deaf || !voice_client.output_stream ||
        !voice_client.audio_sink || voice_client.audio_sink->error() != QAudio::NoError ||
        voice_client.audio_sink->state() == QAudio::StoppedState) {
        return;
    }

    QByteArray mixed_pcm(VOICE_AUDIO_FRAME_SIZE, Qt::Uninitialized);
    for (int i = 0; i < VOICE_AUDIO_FRAME_SIZE / 2; ++i) {
        qint32 averaged_sample = mixed_samples[i] / active_peers;
        qint16 sample = static_cast<qint16>(qBound(-32768, averaged_sample, 32767));
        qToLittleEndian<qint16>(
            sample, reinterpret_cast<uchar *>(mixed_pcm.data() + i * 2));
    }

    qint64 written = voice_client.output_stream->write(mixed_pcm);
    if (written < 0) {
        qWarning() << "Playback write failed, triggering device error recovery";
        voice_handle_output_device_error();
    } else if (written != mixed_pcm.size()) {
        qWarning() << "Playback accepted" << written << "of" << mixed_pcm.size() << "mixed audio bytes";
    }
}

inline void voice_set_input_device_impl(const QByteArray &device_id) {
    if (voice_client.input_device_id == device_id) return;
    voice_client.input_device_id = device_id;
    voice_client.pending_pcm.clear();
    if (voice_client.current_room_id > 0 || voice_mic_test_active) voice_start_audio_input();
}

inline void voice_set_output_device_impl(const QByteArray &device_id) {
    if (voice_client.output_device_id == device_id) return;
    voice_client.output_device_id = device_id;
    if (voice_client.current_room_id > 0 || voice_mic_test_active) voice_start_audio_output();
}

inline void voice_clear_incoming_audio() {
    for (auto it = voice_client.incoming_audio.begin(); it != voice_client.incoming_audio.end(); ++it) {
        if (it.value().decoder) opus_decoder_destroy(it.value().decoder);
    }
    voice_client.incoming_audio.clear();
    QSet<uint64_t> previous_speakers = voice_client.active_speakers;
    voice_client.active_speakers.clear();
    if (voice_client.current_room_id > 0 && !voice_client.is_mute &&
        voice_client.last_local_voice_activity_at > 0 &&
        QDateTime::currentMSecsSinceEpoch() - voice_client.last_local_voice_activity_at <= 250) {
        voice_client.active_speakers.insert(voice_client.user_id);
    }
    if (voice_client.active_speakers != previous_speakers) {
        voice_emit_active_speakers(voice_client.active_speakers);
    }
}

inline void voice_handle_datagram(const QByteArray &data, uint64_t generation) {
    if (generation != voice_client.start_generation ||
        data.size() < static_cast<int>(sizeof(voice_packet_header_t))) {
        return;
    }

    voice_packet_header_t header;
    std::memcpy(&header, data.constData(), sizeof(header));
    if (header.magic != 0x4543484F ||
        header.room_id != voice_client.current_room_id ||
        header.payload_size != data.size() -
            static_cast<int>(sizeof(voice_packet_header_t)) ||
        header.packet_type != VOICE_DATA || voice_client.is_deaf) {
        return;
    }

    QByteArray encoded_audio = data.mid(sizeof(voice_packet_header_t));
    if (encoded_audio.isEmpty() || encoded_audio.size() > VOICE_MAX_AUDIO_PAYLOAD) {
        return;
    }

    static uint64_t received_audio_packets = 0;
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto &peer = voice_client.incoming_audio[header.user_id];
    if (!peer.decoder) {
        int opus_error = OPUS_OK;
        peer.decoder = opus_decoder_create(
            VOICE_AUDIO_SAMPLE_RATE, 1, &opus_error);
        if (!peer.decoder || opus_error != OPUS_OK) {
            qWarning() << "Could not create Opus decoder:"
                       << opus_strerror(opus_error);
            peer.decoder = nullptr;
            voice_client.incoming_audio.remove(header.user_id);
            return;
        }
    }

    peer.last_voice_activity_at = now;
    if (!voice_client.active_speakers.contains(header.user_id)) {
        voice_client.active_speakers.insert(header.user_id);
        voice_emit_active_speakers(voice_client.active_speakers);
    }
    peer.encoded_packets.enqueue(encoded_audio);
    peer.last_packet_at = now;

    constexpr int max_queued_packets = 6;
    while (peer.encoded_packets.size() > max_queued_packets) {
        peer.encoded_packets.dequeue();
    }

    // if (++received_audio_packets == 1 || received_audio_packets % 100 == 0) {
    //     qDebug() << "Received Opus audio packets:" << received_audio_packets;
    // }
}

inline void voice_send_packet(uint8_t packet_type, const QByteArray &payload) {
    if (!voice_client.udp_ready || voice_client.current_room_id == 0) return;
    if (payload.size() > VOICE_MAX_AUDIO_PAYLOAD) {
        qWarning() << "Rejected invalid voice audio payload size:" << payload.size();
        return;
    }

    voice_packet_header_t hdr;
    hdr.magic = 0x4543484F;
    hdr.packet_type = packet_type;
    hdr.user_id = voice_client.user_id;
    hdr.room_id = voice_client.current_room_id;
    hdr.seq = ++voice_client.tx_seq;
    hdr.is_mute = voice_client.is_mute ? 1 : 0;
    hdr.is_deaf = voice_client.is_deaf ? 1 : 0;
    hdr.payload_size = (uint16_t)payload.size();

    QByteArray packet = voice_pack_udp_datagram(hdr, payload);
    if (packet.isEmpty()) return;

    voice_udp_send_packet(packet, voice_client.server_address,
                          voice_client.server_port);
}

inline bool voice_send_stream_packet(uint8_t packet_type, const QByteArray &payload) {
    if (payload.isEmpty() || payload.size() > STREAM_MAX_UDP_PAYLOAD) return false;

    voice_packet_header_t hdr;
    QHostAddress addr;
    quint16 port = 0;
    {
        QMutexLocker lk(&voice_stream_target.mutex);
        if (!voice_stream_target.active || voice_stream_target.room_id == 0 || voice_stream_target.port == 0) {
            return false;
        }
        hdr.magic = 0x4543484F;
        hdr.packet_type = packet_type;
        hdr.user_id = voice_stream_target.user_id;
        hdr.room_id = voice_stream_target.room_id;
        hdr.seq = ++voice_stream_target.tx_seq;
        hdr.is_mute = voice_ui_state.is_mute ? 1 : 0;
        hdr.is_deaf = voice_ui_state.is_deaf ? 1 : 0;
        hdr.payload_size = static_cast<uint16_t>(payload.size());
        addr = voice_stream_target.address;
        port = voice_stream_target.port;
    }

    QByteArray packet = voice_pack_udp_datagram(hdr, payload);
    if (packet.isEmpty()) return false;

    voice_udp_send_packet(packet, addr, port);
    return true;
}

inline bool voice_send_stream_batch(uint8_t packet_type, const QVector<QByteArray> &payloads) {
    if (payloads.isEmpty()) return false;

    uint64_t uid = 0;
    uint64_t rid = 0;
    QHostAddress addr;
    quint16 port = 0;
    uint32_t base_seq = 0;
    {
        QMutexLocker lk(&voice_stream_target.mutex);
        if (!voice_stream_target.active || voice_stream_target.room_id == 0 || voice_stream_target.port == 0) {
            return false;
        }
        uid = voice_stream_target.user_id;
        rid = voice_stream_target.room_id;
        addr = voice_stream_target.address;
        port = voice_stream_target.port;
        base_seq = voice_stream_target.tx_seq;
        voice_stream_target.tx_seq += static_cast<uint32_t>(payloads.size());
    }

    uint8_t mute_flag = voice_ui_state.is_mute ? 1 : 0;
    uint8_t deaf_flag = voice_ui_state.is_deaf ? 1 : 0;

    QVector<QByteArray> packets;
    packets.reserve(payloads.size());
    for (int i = 0; i < payloads.size(); ++i) {
        const QByteArray &pl = payloads[i];
        if (pl.isEmpty() || pl.size() > STREAM_MAX_UDP_PAYLOAD) continue;
        voice_packet_header_t hdr;
        hdr.magic = 0x4543484F;
        hdr.packet_type = packet_type;
        hdr.user_id = uid;
        hdr.room_id = rid;
        hdr.seq = base_seq + static_cast<uint32_t>(i + 1);
        hdr.is_mute = mute_flag;
        hdr.is_deaf = deaf_flag;
        hdr.payload_size = static_cast<uint16_t>(pl.size());

        QByteArray pkt = voice_pack_udp_datagram(hdr, pl);
        if (!pkt.isEmpty()) {
            packets.append(std::move(pkt));
        }
    }

    if (packets.isEmpty()) return false;

    voice_udp_worker_t &worker = voice_udp_worker();
    return QMetaObject::invokeMethod(
        worker.context, [&worker, packets = std::move(packets), addr, port]() {
            if (!worker.socket) return;
            for (int i = 0; i < packets.size(); ++i) {
                worker.socket->writeDatagram(packets[i], addr, port);
            }
        }, Qt::QueuedConnection);
}

inline void voice_stop_channel_impl(bool notify_server) {
    if (voice_client.current_room_id == 0) return;

    ++voice_client.start_generation;
    uint64_t old_rid = voice_client.current_room_id;
    if (notify_server) {
        voice_send_packet(VOICE_LEAVE);
        voice_request_leave_room(old_rid);
    }

    if (voice_client.ping_timer) {
        QTimer *old_ping = voice_client.ping_timer;
        voice_client.ping_timer = nullptr;
        old_ping->stop();
        old_ping->deleteLater();
    }

    voice_client.current_active_input_device_id.clear();
    voice_client.current_active_output_device_id.clear();

    if (voice_client.audio_source) {
        QAudioSource *old_src = voice_client.audio_source;
        QIODevice *old_io = voice_client.input_stream;
        voice_client.audio_source = nullptr;
        voice_client.input_stream = nullptr;
        if (old_io) old_io->disconnect();
        old_src->disconnect();
        old_src->reset();
        old_src->deleteLater();
    }

    if (voice_client.audio_sink) {
        QAudioSink *old_sink = voice_client.audio_sink;
        voice_client.audio_sink = nullptr;
        voice_client.output_stream = nullptr;
        old_sink->disconnect();
        old_sink->reset();
        old_sink->deleteLater();
    }

    if (voice_client.playback_timer) {
        QTimer *old_t = voice_client.playback_timer;
        voice_client.playback_timer = nullptr;
        old_t->stop();
        old_t->deleteLater();
    }

    {
        QMutexLocker lk(&voice_stream_target.mutex);
        voice_stream_target.active = false;
        voice_stream_target.room_id = 0;
        voice_stream_target.port = 0;
    }

    voice_udp_close();
    voice_client.udp_ready = false;
    {
        QMutexLocker lk(&voice_udp_crypto.mutex);
        if (voice_udp_crypto.room_id == old_rid) {
            voice_udp_crypto.room_id = 0;
            voice_udp_crypto.current_key.clear();
            voice_udp_crypto.prev_key.clear();
            voice_udp_crypto.prev_key_expires_ms = 0;
            voice_udp_crypto.tx_nonce = 0;
            voice_udp_crypto.enabled = false;
        }
    }

    voice_client.current_room_id = 0;
    voice_client.current_room_name.clear();
    voice_client.tx_seq = 0;
    voice_client.pending_pcm.clear();
    voice_client.last_local_voice_activity_at = 0;
    voice_clear_incoming_audio();
    if (voice_client.encoder) {
        opus_encoder_destroy(voice_client.encoder);
        voice_client.encoder = nullptr;
    }

    sound_play_voice_leave();
    // qDebug() << "Voice channel closed for room:" << old_rid;
    voice_emit_state_changed(false, 0, "");
}

inline void voice_finish_start_channel(
    uint64_t room_id, const QString &room_name, const QString &host,
    quint16 port, const QHostAddress &server_address, uint64_t start_generation) {
    if (voice_client.start_generation != start_generation ||
        voice_client.current_room_id != room_id) {
        return;
    }

    voice_client.server_host = host;
    voice_client.server_address = server_address;
    voice_client.server_port = port;

    QString udp_error;
    voice_client.udp_ready = voice_udp_open(start_generation, udp_error);
    if (!voice_client.udp_ready) {
        voice_fail_start_channel(
            room_id, start_generation,
            "Could not open voice UDP socket: " + udp_error);
        return;
    }

    {
        QMutexLocker lk(&voice_stream_target.mutex);
        voice_stream_target.active = true;
        voice_stream_target.user_id = voice_client.user_id;
        voice_stream_target.room_id = room_id;
        voice_stream_target.address = server_address;
        voice_stream_target.port = port;
        voice_stream_target.tx_seq = 0;
    }

    voice_start_audio_input();
    voice_start_audio_output();
    voice_clear_incoming_audio();
    voice_client.playback_timer = new QTimer();
    QObject::connect(voice_client.playback_timer, &QTimer::timeout, voice_play_audio_frame);
    voice_client.playback_timer->start(10);

    voice_client.ping_timer = new QTimer();
    QObject::connect(voice_client.ping_timer, &QTimer::timeout, []() {
        voice_send_packet(VOICE_PING);
    });
    voice_client.ping_timer->start(2000);

    voice_send_packet(VOICE_STATE);
    voice_send_packet(VOICE_PING);

    // qDebug() << "Voice channel connected to room:" << room_id << room_name;
    voice_emit_state_changed(true, room_id, room_name);
    sound_play_voice_join();
}

inline void voice_fail_start_channel(
    uint64_t room_id, uint64_t start_generation, const QString &error) {
    if (voice_client.start_generation != start_generation ||
        voice_client.current_room_id != room_id) {
        return;
    }

    qWarning() << error;
    voice_request_leave_room(room_id);
    voice_client.current_room_id = 0;
    voice_client.current_room_name.clear();
    voice_client.last_local_voice_activity_at = 0;
    voice_clear_incoming_audio();
    voice_emit_state_changed(false, 0, "");
}

inline void voice_start_channel_impl(
    uint64_t room_id, const QString &room_name, const QString &server_entry,
    uint64_t user_id) {
    if (voice_client.current_room_id == room_id) {
        // Clicking active voice room toggles disconnect
        voice_stop_channel_impl(true);
        return;
    }

    if (voice_client.current_room_id > 0) {
        voice_stop_channel_impl(true);
    }

    uint64_t start_generation = ++voice_client.start_generation;
    voice_client.current_room_id = room_id;
    voice_client.user_id = user_id;
    voice_client.current_room_name = room_name;

    QString parsed_server_entry = server_entry.trimmed();
    QString host;
    quint16 port = 5555;
    {
        QReadLocker lock(&config.lock);
        port = static_cast<quint16>(qBound(1, config.default_port, 65535));
    }

    if (parsed_server_entry.startsWith("[")) {
        int closing_bracket = parsed_server_entry.indexOf(']');
        if (closing_bracket < 0) {
            voice_fail_start_channel(
                room_id, start_generation,
                "Invalid voice server address: " + parsed_server_entry);
            return;
        }

        host = parsed_server_entry.mid(1, closing_bracket - 1);
        QString port_text = parsed_server_entry.mid(closing_bracket + 1);
        if (!port_text.isEmpty()) {
            bool port_ok = false;
            uint parsed_port = port_text.startsWith(':')
                                   ? port_text.mid(1).toUInt(&port_ok)
                                   : 0;
            if (!port_ok || parsed_port == 0 || parsed_port > 65535) {
                voice_fail_start_channel(
                    room_id, start_generation,
                    "Invalid voice server port: " + parsed_server_entry);
                return;
            }
            port = static_cast<quint16>(parsed_port);
        }
    } else {
        int colon_index = parsed_server_entry.lastIndexOf(':');
        if (colon_index > 0 && parsed_server_entry.indexOf(':') == colon_index) {
            bool port_ok = false;
            uint parsed_port = parsed_server_entry.mid(colon_index + 1).toUInt(&port_ok);
            if (port_ok && parsed_port > 0 && parsed_port <= 65535) {
                host = parsed_server_entry.left(colon_index);
                port = static_cast<quint16>(parsed_port);
            } else {
                host = parsed_server_entry;
            }
        } else {
            host = parsed_server_entry;
        }
    }

    if (host.isEmpty()) {
        voice_fail_start_channel(
            room_id, start_generation, "Voice server address is empty");
        return;
    }

    QHostAddress server_address(host);
    if (!server_address.isNull()) {
        voice_finish_start_channel(
            room_id, room_name, host, port, server_address, start_generation);
        return;
    }

    QHostInfo::lookupHost(
        host, voice_worker().context,
        [room_id, room_name, host, port, start_generation](const QHostInfo &host_info) {
            if (voice_client.start_generation != start_generation ||
                voice_client.current_room_id != room_id) {
                return;
            }

            QHostAddress resolved_address;
            for (const QHostAddress &address : host_info.addresses()) {
                if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                    resolved_address = address;
                    break;
                }
                if (resolved_address.isNull()) resolved_address = address;
            }

            if (resolved_address.isNull()) {
                voice_fail_start_channel(
                    room_id, start_generation,
                    "Could not resolve voice server host: " + host);
                return;
            }

            voice_finish_start_channel(
                room_id, room_name, host, port, resolved_address, start_generation);
        });
}

inline void voice_toggle_mute_impl() {
    voice_client.is_mute = !voice_client.is_mute;
    if (voice_client.is_mute) {
        voice_update_local_speaker(false, QDateTime::currentMSecsSinceEpoch());
    }
    voice_send_packet(VOICE_STATE);
    voice_emit_state_changed(
        voice_client.current_room_id > 0,
        voice_client.current_room_id,
        voice_client.current_room_name);
}

inline void voice_toggle_deaf_impl() {
    voice_client.is_deaf = !voice_client.is_deaf;
    if (voice_client.is_deaf) voice_clear_incoming_audio();
    voice_send_packet(VOICE_STATE);
    voice_emit_state_changed(
        voice_client.current_room_id > 0,
        voice_client.current_room_id,
        voice_client.current_room_name);
}

inline void start_voice_channel(uint64_t room_id, const QString &room_name) {
    QString server_entry = client.server.address;
    uint64_t user_id = client.user_id;
    voice_post([room_id, room_name, server_entry, user_id]() {
        voice_start_channel_impl(room_id, room_name, server_entry, user_id);
    });
}

inline void stop_voice_channel(bool notify_server = true) {
    voice_post([notify_server]() { voice_stop_channel_impl(notify_server); });
}

inline void toggle_voice_mute() {
    voice_post([]() { voice_toggle_mute_impl(); });
}

inline void toggle_voice_deaf() {
    voice_post([]() { voice_toggle_deaf_impl(); });
}

inline void voice_set_bitrate(int bitrate_kbps, bool persist = true) {
    int bounded_bitrate = qBound(16, bitrate_kbps, 128);
    voice_ui_state.bitrate_kbps = bounded_bitrate;
    voice_post([bounded_bitrate, persist]() {
        voice_set_bitrate_impl(bounded_bitrate, persist);
    });
}

inline void voice_set_input_device(const QByteArray &device_id) {
    voice_ui_state.input_device_id = device_id;
    voice_post([device_id]() { voice_set_input_device_impl(device_id); });
}

inline void voice_set_output_device(const QByteArray &device_id) {
    voice_ui_state.output_device_id = device_id;
    sound_set_preferred_device_id(device_id);
    voice_post([device_id]() { voice_set_output_device_impl(device_id); });
}

inline void voice_worker_shutdown(bool wait_for_stop = false) {
    voice_worker_t &worker = voice_worker();
    if (!worker.thread.isRunning() || !worker.context) return;
    bool queued = QMetaObject::invokeMethod(
        worker.context, []() {
            voice_stop_channel_impl(false);
            voice_udp_shutdown();
            QThread::currentThread()->quit();
        }, Qt::QueuedConnection);
    if (!queued) {
        qWarning() << "Could not queue voice worker shutdown.";
        worker.thread.quit();
    }
    if (wait_for_stop) {
        worker.thread.wait();
        worker.context = nullptr;
    }
}

inline void voice_start_mic_test() {
    voice_post([]() {
        voice_mic_test_active = true;
        if (!voice_client.audio_source) {
            voice_start_audio_input();
        }
        if (!voice_client.audio_sink) {
            voice_start_audio_output();
        }
    });
}

inline void voice_stop_mic_test() {
    voice_post([]() {
        voice_mic_test_active = false;
        if (voice_client.current_room_id == 0) {
            voice_client.current_active_input_device_id.clear();
            voice_client.current_active_output_device_id.clear();
            if (voice_client.audio_source) {
                QAudioSource *old_src = voice_client.audio_source;
                QIODevice *old_io = voice_client.input_stream;
                voice_client.audio_source = nullptr;
                voice_client.input_stream = nullptr;
                if (old_io) old_io->disconnect();
                old_src->disconnect();
                old_src->reset();
                old_src->deleteLater();
            }
            if (voice_client.audio_sink) {
                QAudioSink *old_sink = voice_client.audio_sink;
                voice_client.audio_sink = nullptr;
                voice_client.output_stream = nullptr;
                old_sink->disconnect();
                old_sink->reset();
                old_sink->deleteLater();
            }
        }
    });
}

#endif // CLIENT_VOICE_H
