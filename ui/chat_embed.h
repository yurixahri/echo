#ifndef CHAT_EMBED_H
#define CHAT_EMBED_H

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QLinearGradient>
#include <QPolygonF>
#include <QPixmap>
#include <QRegularExpression>
#include <QUrl>
#include <QDesktopServices>
#include <QMenu>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QFileInfo>
#include <QMouseEvent>
#include <functional>
#include "utils/theme.h"

struct url_embed_meta_t {
    QString url;
    QString site_name;
    QString title;
    QString description;
    QString author;
    QString thumbnail_url;
    QByteArray thumbnail_data;
    bool is_video = false;
    QString video_id;
    QString platform; // "youtube", "tiktok", "vimeo", "twitch", "video", "generic"
    bool is_loaded = false;
    bool has_error = false;
};

inline QString extract_first_url(const QString &text) {
    static const QRegularExpression url_regex(
        R"((https?:\/\/[^\s<>"'{}|\\^`]+))",
        QRegularExpression::CaseInsensitiveOption
    );
    QRegularExpressionMatch match = url_regex.match(text);
    if (match.hasMatch()) {
        QString u = match.captured(1);
        while (u.endsWith('.') || u.endsWith(',') || u.endsWith(')') ||
               u.endsWith(']') || u.endsWith('!') || u.endsWith(';') ||
               u.endsWith('"') || u.endsWith('\'')) {
            u.chop(1);
        }
        return u;
    }
    return QString();
}

inline QString decode_html_entities(QString text) {
    text.replace("&quot;", "\"");
    text.replace("&apos;", "'");
    text.replace("&#39;", "'");
    text.replace("&lt;", "<");
    text.replace("&gt;", ">");
    text.replace("&amp;", "&");
    text.replace("&#x2F;", "/");
    text.replace("&nbsp;", " ");
    return text.trimmed();
}

inline QPixmap create_video_thumbnail_with_play_btn(QPixmap src, const QSize &target_size, const QString &platform) {
    if (src.isNull() || target_size.isEmpty()) return QPixmap();

    // YouTube 4:3 letterbox removal (hqdefault.jpg has 45px black letterbox padding at top and bottom)
    if (src.width() == 480 && src.height() == 360) {
        src = src.copy(0, 45, 480, 270);
    } else if (src.width() == 640 && src.height() == 480) {
        src = src.copy(0, 60, 640, 360);
    }

    QPixmap base = src.scaled(target_size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    int crop_x = qMax(0, (base.width() - target_size.width()) / 2);
    int crop_y = qMax(0, (base.height() - target_size.height()) / 2);
    QPixmap cropped = base.copy(crop_x, crop_y, target_size.width(), target_size.height());

    QPixmap result(target_size);
    result.fill(Qt::transparent);

    QPainter painter(&result);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QPainterPath path;
    path.addRoundedRect(0, 0, target_size.width(), target_size.height(), 6, 6);
    painter.setClipPath(path);
    painter.drawPixmap(0, 0, cropped);

    // Subtle dark gradient at bottom for contrast
    QLinearGradient grad(0, target_size.height() * 0.6, 0, target_size.height());
    grad.setColorAt(0, QColor(0, 0, 0, 0));
    grad.setColorAt(1, QColor(0, 0, 0, 140));
    painter.fillRect(0, target_size.height() * 0.6, target_size.width(), target_size.height() * 0.4, grad);

    // Modern Play Badge in center
    int cx = target_size.width() / 2;
    int cy = target_size.height() / 2;

    if (platform == "youtube") {
        // Iconic YouTube Red Badge: 54 x 36 rounded rectangle
        int bw = 54;
        int bh = 36;
        int bx = cx - bw / 2;
        int by = cy - bh / 2;

        painter.setBrush(QColor(255, 0, 0, 225));
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(bx, by, bw, bh, 9, 9);

        // White triangle inside
        painter.setBrush(Qt::white);
        int tw = 14;
        int th = 16;
        QPolygonF tri;
        tri << QPointF(cx - tw / 3, cy - th / 2)
            << QPointF(cx + tw * 2 / 3, cy)
            << QPointF(cx - tw / 3, cy + th / 2);
        painter.drawPolygon(tri);
    } else {
        // Glassmorphic translucent dark circle with crisp border
        int r = qMin(22, target_size.height() / 6);
        painter.setBrush(QColor(0, 0, 0, 180));
        painter.setPen(QPen(QColor(255, 255, 255, 140), 1.5));
        painter.drawEllipse(QPoint(cx, cy), r, r);

        painter.setBrush(Qt::white);
        painter.setPen(Qt::NoPen);
        int tw = r * 0.7;
        int th = r * 0.8;
        QPolygonF tri;
        tri << QPointF(cx - tw / 3, cy - th / 2)
            << QPointF(cx + tw * 2 / 3, cy)
            << QPointF(cx - tw / 3, cy + th / 2);
        painter.drawPolygon(tri);
    }

    return result;
}

inline QPixmap create_rounded_embed_image(const QPixmap &src, const QSize &target_size) {
    if (src.isNull() || target_size.isEmpty()) return QPixmap();

    QPixmap base = src.scaled(target_size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    int crop_x = qMax(0, (base.width() - target_size.width()) / 2);
    int crop_y = qMax(0, (base.height() - target_size.height()) / 2);
    QPixmap cropped = base.copy(crop_x, crop_y, target_size.width(), target_size.height());

    QPixmap result(target_size);
    result.fill(Qt::transparent);

    QPainter painter(&result);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QPainterPath path;
    path.addRoundedRect(0, 0, target_size.width(), target_size.height(), 6, 6);
    painter.setClipPath(path);
    painter.drawPixmap(0, 0, cropped);

    return result;
}

class UrlEmbedManager {
public:
    QNetworkAccessManager nam;
    QMap<QString, url_embed_meta_t> cache;
    QMap<QString, QList<std::function<void(const url_embed_meta_t &)>>> pending_callbacks;

    static UrlEmbedManager &instance() {
        static UrlEmbedManager mgr;
        return mgr;
    }

    url_embed_meta_t detect_platform(const QString &url) {
        url_embed_meta_t meta;
        meta.url = url;

        // YouTube
        static const QRegularExpression yt_regex(
            R"((?:youtu\.be\/|youtube\.com\/(?:watch\?(?:.*&)?v=|embed\/|v\/|shorts\/))([a-zA-Z0-9_-]{11}))",
            QRegularExpression::CaseInsensitiveOption
        );
        QRegularExpressionMatch m = yt_regex.match(url);
        if (m.hasMatch()) {
            meta.platform = "youtube";
            meta.site_name = "YouTube";
            meta.is_video = true;
            meta.video_id = m.captured(1);
            meta.title = "YouTube Video";
            meta.thumbnail_url = QString("https://img.youtube.com/vi/%1/hqdefault.jpg").arg(meta.video_id);
            return meta;
        }

        // Vimeo
        static const QRegularExpression vimeo_regex(
            R"(vimeo\.com\/(?:video\/)?([0-9]+))",
            QRegularExpression::CaseInsensitiveOption
        );
        if (vimeo_regex.match(url).hasMatch()) {
            meta.platform = "vimeo";
            meta.site_name = "Vimeo";
            meta.is_video = true;
            meta.title = "Vimeo Video";
            return meta;
        }

        // TikTok
        static const QRegularExpression tiktok_regex(
            R"(tiktok\.com\/)",
            QRegularExpression::CaseInsensitiveOption
        );
        if (tiktok_regex.match(url).hasMatch()) {
            meta.platform = "tiktok";
            meta.site_name = "TikTok";
            meta.is_video = true;
            meta.title = "TikTok Video";
            return meta;
        }

        // Twitch
        static const QRegularExpression twitch_regex(
            R"(twitch\.tv\/)",
            QRegularExpression::CaseInsensitiveOption
        );
        if (twitch_regex.match(url).hasMatch()) {
            meta.platform = "twitch";
            meta.site_name = "Twitch";
            meta.is_video = true;
            meta.title = "Twitch Stream";
            return meta;
        }

        // Direct Video
        if (url.endsWith(".mp4", Qt::CaseInsensitive) ||
            url.endsWith(".webm", Qt::CaseInsensitive) ||
            url.endsWith(".mov", Qt::CaseInsensitive) ||
            url.endsWith(".mkv", Qt::CaseInsensitive)) {
            meta.platform = "video";
            meta.site_name = "Video";
            meta.is_video = true;
            meta.title = QFileInfo(QUrl(url).path()).fileName();
            meta.is_loaded = true;
            return meta;
        }

        // Direct Image
        if (url.endsWith(".png", Qt::CaseInsensitive) ||
            url.endsWith(".jpg", Qt::CaseInsensitive) ||
            url.endsWith(".jpeg", Qt::CaseInsensitive) ||
            url.endsWith(".gif", Qt::CaseInsensitive) ||
            url.endsWith(".webp", Qt::CaseInsensitive)) {
            meta.platform = "image";
            meta.site_name = QUrl(url).host();
            meta.title = QFileInfo(QUrl(url).path()).fileName();
            meta.thumbnail_url = url;
            return meta;
        }

        // Generic Web
        meta.platform = "generic";
        meta.site_name = QUrl(url).host();
        meta.title = meta.site_name;
        return meta;
    }

    void fetch_metadata(const QString &url, std::function<void(const url_embed_meta_t &)> callback) {
        if (cache.contains(url)) {
            const url_embed_meta_t &cached = cache[url];
            if (cached.is_loaded || cached.has_error) {
                callback(cached);
                return;
            }
            pending_callbacks[url].append(callback);
            return;
        }

        url_embed_meta_t meta = detect_platform(url);
        cache[url] = meta;
        pending_callbacks[url].append(callback);

        if (meta.platform == "video" && meta.is_loaded) {
            dispatch_callbacks(url);
            return;
        }

        if (meta.platform == "youtube") {
            fetch_youtube_oembed(url, meta.video_id);
            return;
        }

        if (meta.platform == "vimeo") {
            fetch_oembed(url, QString("https://vimeo.com/api/oembed.json?url=%1").arg(QString::fromUtf8(QUrl::toPercentEncoding(url))));
            return;
        }

        if (meta.platform == "tiktok") {
            fetch_oembed(url, QString("https://www.tiktok.com/oembed?url=%1").arg(QString::fromUtf8(QUrl::toPercentEncoding(url))));
            return;
        }

        if (meta.platform == "image") {
            fetch_thumbnail(url, meta.thumbnail_url);
            return;
        }

        fetch_opengraph_html(url);
    }

    void fetch_youtube_oembed(const QString &original_url, const QString &video_id) {
        QString oembed_url = QString("https://www.youtube.com/oembed?url=https://www.youtube.com/watch?v=%1&format=json").arg(video_id);
        QNetworkRequest req{QUrl(oembed_url)};
        req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) EchoClient/1.0");
        QNetworkReply *reply = nam.get(req);
        QTimer::singleShot(6000, reply, [reply]() {
            if (reply && reply->isRunning()) reply->abort();
        });

        QObject::connect(reply, &QNetworkReply::finished, [this, reply, original_url]() {
            reply->deleteLater();
            url_embed_meta_t &meta = cache[original_url];
            if (reply->error() == QNetworkReply::NoError) {
                QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
                if (doc.isObject()) {
                    QJsonObject obj = doc.object();
                    QString t = obj["title"].toString();
                    if (!t.isEmpty()) meta.title = t;
                    meta.author = obj["author_name"].toString();
                    QString th = obj["thumbnail_url"].toString();
                    if (!th.isEmpty()) meta.thumbnail_url = th;
                }
            }
            fetch_thumbnail(original_url, meta.thumbnail_url);
        });
    }

    void fetch_oembed(const QString &original_url, const QString &endpoint) {
        QNetworkRequest req{QUrl(endpoint)};
        req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) EchoClient/1.0");
        QNetworkReply *reply = nam.get(req);
        QTimer::singleShot(6000, reply, [reply]() {
            if (reply && reply->isRunning()) reply->abort();
        });

        QObject::connect(reply, &QNetworkReply::finished, [this, reply, original_url]() {
            reply->deleteLater();
            url_embed_meta_t &meta = cache[original_url];
            if (reply->error() == QNetworkReply::NoError) {
                QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
                if (doc.isObject()) {
                    QJsonObject obj = doc.object();
                    QString t = obj["title"].toString();
                    if (!t.isEmpty()) meta.title = t;
                    meta.author = obj["author_name"].toString();
                    QString prov = obj["provider_name"].toString();
                    if (!prov.isEmpty()) meta.site_name = prov;
                    meta.thumbnail_url = obj["thumbnail_url"].toString();
                }
            }
            if (!meta.thumbnail_url.isEmpty()) {
                fetch_thumbnail(original_url, meta.thumbnail_url);
            } else {
                meta.is_loaded = true;
                dispatch_callbacks(original_url);
            }
        });
    }



    void fetch_opengraph_html( const QString &url ) {
        QNetworkRequest req{ QUrl(url) };
        req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

        QNetworkReply *reply = nam.get(req);
        QTimer::singleShot(6000, reply, [reply]() {
            if (reply && reply->isRunning()) reply->abort();
        });

        QObject::connect(reply, &QNetworkReply::finished, [this, reply, url]() {
            reply->deleteLater();
            url_embed_meta_t &meta = cache[url];
            if (reply->error() == QNetworkReply::NoError) {
                QByteArray data = reply->read(65536);
                QString html = QString::fromUtf8(data);
                parse_opengraph(html, url, meta);
            } else {
                meta.has_error = true;
            }

            if (!meta.thumbnail_url.isEmpty()) {
                fetch_thumbnail(url, meta.thumbnail_url);
            } else {
                meta.is_loaded = true;
                dispatch_callbacks(url);
            }
        });
    }

    void fetch_thumbnail(const QString &original_url, const QString &img_url) {
        if (img_url.isEmpty()) {
            cache[original_url].is_loaded = true;
            dispatch_callbacks(original_url);
            return;
        }

        QNetworkRequest req{QUrl(img_url)};
        req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

        QNetworkReply *reply = nam.get(req);
        QTimer::singleShot(6000, reply, [reply]() {
            if (reply && reply->isRunning()) reply->abort();
        });

        QObject::connect(reply, &QNetworkReply::finished, [this, reply, original_url]() {
            reply->deleteLater();
            url_embed_meta_t &meta = cache[original_url];
            if (reply->error() == QNetworkReply::NoError) {
                meta.thumbnail_data = reply->readAll();
            }
            meta.is_loaded = true;
            dispatch_callbacks(original_url);
        });
    }

    void parse_opengraph(const QString &html, const QString &page_url, url_embed_meta_t &meta) {
        static const QRegularExpression site_regex(R"(<meta[^>]+(?:property|name)=["']og:site_name["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression og_title_regex(R"(<meta[^>]+(?:property|name)=["']og:title["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression title_regex(R"(<title[^>]*>([^<]*)<\/title>)", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression og_desc_regex(R"(<meta[^>]+(?:property|name)=["']og:description["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression meta_desc_regex(R"(<meta[^>]+name=["']description["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression og_img_regex(R"(<meta[^>]+(?:property|name)=["']og:image["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression og_vid_regex(R"(<meta[^>]+(?:property|name)=["'](?:og:video|og:video:url)["'][^>]+content=["']([^"']*)["'])", QRegularExpression::CaseInsensitiveOption);

        QRegularExpressionMatch m;
        if ((m = site_regex.match(html)).hasMatch()) {
            meta.site_name = decode_html_entities(m.captured(1));
        }
        if (meta.site_name.isEmpty()) {
            meta.site_name = QUrl(page_url).host();
        }

        if ((m = og_title_regex.match(html)).hasMatch()) {
            meta.title = decode_html_entities(m.captured(1));
        } else if ((m = title_regex.match(html)).hasMatch()) {
            meta.title = decode_html_entities(m.captured(1));
        }

        if ((m = og_desc_regex.match(html)).hasMatch()) {
            meta.description = decode_html_entities(m.captured(1));
        } else if ((m = meta_desc_regex.match(html)).hasMatch()) {
            meta.description = decode_html_entities(m.captured(1));
        }

        if ((m = og_img_regex.match(html)).hasMatch()) {
            QString img = m.captured(1).trimmed();
            if (!img.isEmpty()) {
                meta.thumbnail_url = QUrl(page_url).resolved(QUrl(img)).toString();
            }
        }

        if (og_vid_regex.match(html).hasMatch()) {
            meta.is_video = true;
        }
    }

    void dispatch_callbacks(const QString &url) {
        if (!pending_callbacks.contains(url)) return;
        const auto &meta = cache[url];
        auto callbacks = pending_callbacks.take(url);
        for (const auto &cb : callbacks) {
            if (cb) cb(meta);
        }
    }
};

inline void apply_chat_embed_card_theme(QWidget *card) {
    if (!card) return;
    QString platform = card->property("embed_platform").toString();
    QString accent_color = global_theme.primary;
    if (platform == "youtube") accent_color = "#ff0000";
    else if (platform == "vimeo") accent_color = "#00adef";
    else if (platform == "tiktok") accent_color = "#ff0050";
    else if (platform == "twitch") accent_color = "#9146ff";

    card->setStyleSheet(QString(
        "QWidget#chat_embed_card {"
        "  background-color: %1;"
        "  border: 1px solid %2;"
        "  border-left: 4px solid %3;"
        "  border-radius: 6px;"
        "  margin-top: 6px;"
        "}"
        "QLabel#chat_embed_site {"
        "  font-size: 11px; font-weight: bold; color: %4; background: transparent; letter-spacing: 0.6px;"
        "}"
        "QLabel#chat_embed_author {"
        "  font-size: 12px; font-weight: 600; color: %5; background: transparent;"
        "}"
        "QLabel#chat_embed_title {"
        "  font-size: 14px; font-weight: bold; color: %6; background: transparent;"
        "}"
        "QLabel#chat_embed_title:hover { text-decoration: underline; }"
        "QLabel#chat_embed_desc {"
        "  font-size: 12px; color: %4; background: transparent; line-height: 1.3;"
        "}"
        "QLabel#chat_embed_media {"
        "  background: transparent; border-radius: 6px; margin-top: 4px;"
        "}"
    ).arg(
        global_theme.card,             // %1
        global_theme.border,           // %2
        accent_color,                  // %3
        global_theme.muted_foreground, // %4
        global_theme.foreground,       // %5
        global_theme.primary           // %6
    ));
}

inline void update_all_chat_embed_themes(QWidget *root) {
    if (!root) return;
    for (QWidget *card : root->findChildren<QWidget*>("chat_embed_card")) {
        apply_chat_embed_card_theme(card);
    }
}

inline QWidget* create_url_embed_widget(const QString &url, QWidget *parent_bubble, int max_w) {
    if (url.isEmpty()) return nullptr;

    QWidget *card = new QWidget(parent_bubble);
    card->setObjectName("chat_embed_card");
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setCursor(Qt::PointingHandCursor);

    int card_w = qBound(260, max_w - 12, 420);
    card->setMaximumWidth(card_w);

    QVBoxLayout *lay = new QVBoxLayout(card);
    lay->setContentsMargins(12, 10, 12, 10);
    lay->setSpacing(4);

    QLabel *site_lbl = new QLabel(card);
    site_lbl->setObjectName("chat_embed_site");
    site_lbl->setTextInteractionFlags(Qt::NoTextInteraction);
    lay->addWidget(site_lbl);

    QLabel *author_lbl = new QLabel(card);
    author_lbl->setObjectName("chat_embed_author");
    author_lbl->setTextInteractionFlags(Qt::NoTextInteraction);
    author_lbl->hide();
    lay->addWidget(author_lbl);

    QLabel *title_lbl = new QLabel(card);
    title_lbl->setObjectName("chat_embed_title");
    title_lbl->setWordWrap(true);
    title_lbl->setTextInteractionFlags(Qt::NoTextInteraction);
    lay->addWidget(title_lbl);

    QLabel *desc_lbl = new QLabel(card);
    desc_lbl->setObjectName("chat_embed_desc");
    desc_lbl->setWordWrap(true);
    desc_lbl->setTextInteractionFlags(Qt::NoTextInteraction);
    desc_lbl->hide();
    lay->addWidget(desc_lbl);

    QLabel *media_lbl = new QLabel(card);
    media_lbl->setObjectName("chat_embed_media");
    media_lbl->setAlignment(Qt::AlignCenter);
    media_lbl->hide();
    lay->addWidget(media_lbl);

    auto update_ui = [card, parent_bubble, site_lbl, author_lbl, title_lbl, desc_lbl, media_lbl, card_w](const url_embed_meta_t &meta) {
        if (!card) return;

        if (meta.has_error && meta.title.isEmpty() && meta.thumbnail_url.isEmpty()) {
            card->hide();
            return;
        }

        card->setProperty("embed_platform", meta.platform);
        apply_chat_embed_card_theme(card);

        // Site Name
        QString display_site = meta.site_name;
        if (display_site.isEmpty()) display_site = QUrl(meta.url).host();
        site_lbl->setText(display_site.toUpper());

        // Author
        if (!meta.author.isEmpty() && meta.author.toLower() != meta.site_name.toLower()) {
            author_lbl->setText(meta.author);
            author_lbl->show();
        } else {
            author_lbl->hide();
        }

        // Title
        QString display_title = meta.title.isEmpty() ? meta.url : meta.title;
        title_lbl->setText(display_title);
        title_lbl->setToolTip(meta.is_video ? "Click to watch video" : "Click to open link");

        // Description
        if (!meta.description.isEmpty() && meta.description != meta.title) {
            QString display_desc = meta.description;
            if (display_desc.length() > 180) {
                display_desc = display_desc.left(177) + "...";
            }
            desc_lbl->setText(display_desc);
            desc_lbl->show();
        } else {
            desc_lbl->hide();
        }

        // Media Thumbnail
        if (!meta.thumbnail_data.isEmpty()) {
            QPixmap pix;
            if (pix.loadFromData(meta.thumbnail_data)) {
                int thumb_w = qBound(220, card_w - 24, 400);
                int thumb_h = meta.is_video ? (int)(thumb_w * 9.0 / 16.0) : qMin(200, (int)(thumb_w * 0.65));
                QSize sz(thumb_w, thumb_h);
                QPixmap rendered = meta.is_video
                    ? create_video_thumbnail_with_play_btn(pix, sz, meta.platform)
                    : create_rounded_embed_image(pix, sz);
                media_lbl->setPixmap(rendered);
                media_lbl->setFixedSize(sz);
                media_lbl->show();

                if (parent_bubble) {
                    int current_ideal = parent_bubble->property("text_ideal_w").toInt();
                    int needed_w = qMax(current_ideal, card_w + 16);
                    parent_bubble->setProperty("text_ideal_w", needed_w);
                    parent_bubble->setFixedWidth(needed_w);
                }
            }
        }
    };

    class EmbedClickFilter : public QObject {
    public:
        QString target_url;
        explicit EmbedClickFilter(const QString &u, QObject *parent = nullptr)
            : QObject(parent), target_url(u) {}
    protected:
        bool eventFilter(QObject *obj, QEvent *event) override {
            if (event->type() == QEvent::MouseButtonPress) {
                QMouseEvent *me = static_cast<QMouseEvent*>(event);
                if (me->button() == Qt::LeftButton) {
                    QDesktopServices::openUrl(QUrl(target_url));
                    return true;
                }
            }
            return QObject::eventFilter(obj, event);
        }
    };
    card->installEventFilter(new EmbedClickFilter(url, card));

    card->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(card, &QWidget::customContextMenuRequested, [card, url](const QPoint &pos) {
        QMenu menu(card);
        menu.setObjectName("chat_context_menu");
        QAction *open_act = menu.addAction("Open Link in Browser");
        QAction *copy_act = menu.addAction("Copy Link");
        QObject::connect(open_act, &QAction::triggered, [url]() {
            QDesktopServices::openUrl(QUrl(url));
        });
        QObject::connect(copy_act, &QAction::triggered, [url]() {
            QApplication::clipboard()->setText(url);
        });
        menu.exec(card->mapToGlobal(pos));
    });

    url_embed_meta_t prov = UrlEmbedManager::instance().detect_platform(url);
    update_ui(prov);

    QPointer<QWidget> card_ptr(card);
    UrlEmbedManager::instance().fetch_metadata(url, [card_ptr, update_ui](const url_embed_meta_t &meta) {
        if (!card_ptr) return;
        update_ui(meta);
    });

    return card;
}

#endif // CHAT_EMBED_H
