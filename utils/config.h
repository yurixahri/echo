#ifndef CONFIG_H
#define CONFIG_H

#include <QFileInfo>
#include <QReadWriteLock>
#include <QReadLocker>
#include <QWriteLocker>
#include <QSettings>
#include <QMap>
// #include "utils/stringUtils.h"

typedef struct {
    QString address;
    bool is_ssl;
    QString uuid;
    QString password;
    QMap<uint64_t, QString> room_passwords;
    QMap<uint64_t, int> user_volumes;
} server_t;


typedef struct {
    QString username;
    bool is_ssl;
    int default_port = 5555;
    int voice_bitrate_kbps = 40;
    int input_volume = 100;
    int output_volume = 100;
    bool vad_enabled = false;
    int vad_threshold_db = -40;
    bool noise_suppression_enabled = false;
    int noise_suppression_level = 50;
    QString theme = "default";
    bool sfx_enabled = true;
    int sfx_volume = 100;
    QList<server_t> server_list;
    QMap<uint64_t, int> user_volumes;
    int window_width = 1050;
    int window_height = 680;
    bool window_maximized = false;
    bool show_users_panel = false;
    QByteArray splitter_state;

    // FFmpeg Stream Settings (OBS-style)
    QString stream_encoder = "auto";           // auto, h264_amf, h264_nvenc, h264_qsv, libx264, mpeg4
    QString stream_rate_control = "cbr";       // cbr, vbr, cqp
    QString stream_quality_preset = "balanced";// speed, balanced, quality
    int stream_target_bitrate = 5000;          // 500..10000 kbps
    int stream_gop_seconds = 2;                // 1..10 seconds
    QString stream_profile = "main";           // baseline, main, high
    bool stream_filler_data = false;           // CBR filler data
    int stream_qpmin = 18;                     // CQP value / x264 qpmin
    int stream_threads = 4;                    // 0 = auto, 1..16
    QString stream_capture_mode = "auto";      // auto, dxgi, gdi
    QString stream_scale_filter = "fast_bilinear"; // point, fast_bilinear, bilinear
    QString stream_extra_x264_params;

    QReadWriteLock lock;
} config_t;

extern config_t config;

bool write_config();
void write_config_async();
bool get_config();



#endif // CONFIG_H
