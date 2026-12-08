#include "videopreview.h"
#include "timefmt.h"
#include "uitheme.h"
#include "uiicon.h"
#include "playbackcues.h"
#include "springanimation.h"
#include "appconfig.h"
#include "hardwareprobe.h"
#include <QDateTime>
#include <QCursor>
#include <QKeyEvent>
#include <QMediaMetaData>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScreen>
#include <QVBoxLayout>
#include <QWindow>
#include <QTimer>
#include <QTime>
#include <QStyle>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QMoveEvent>
#include <QShowEvent>
#include <QHideEvent>
#include <QDebug>
#include <QImage>
#include <QUrl>
#include <QMetaObject>
#include <QPointer>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// The scrubber's hover-glow is a gentle spring; keep it instant when the
// user has turned Windows' "show animations" off (docs/APPLE_DESIGN.md).
bool playerAnimationsEnabled() {
#ifdef Q_OS_WIN
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return enabled != FALSE;
#endif
    return true;
}

double mainLineH(const SubtitleStyle &s) {
    return qMax(1, s.fontSize) * 1.25 + qMax(0, s.outlineWidth) * 2.0 + 8.0;
}
double transLineH(const SubtitleStyle &s) {
    return qMax(1, s.bilingualFontSize) * 1.25 + 6.0;
}
bool wantsTranslationLine(const SubtitleStyle &s, const SubtitleEntry *e) {
    return s.bilingualEnabled && e && !e->translation.isEmpty();
}

// Top-level window overlay for QVideoWidget: composited by DWM above the
// native D3D/QRhi video surface for both CPU and GPU decode modes. Owned by
// VideoPreview so Windows keeps its Z-order pinned to the app window.
class TopLevelSubtitleOverlay : public QWidget {
public:
    explicit TopLevelSubtitleOverlay(VideoPreview *host)
        : QWidget(host, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint)
        , m_host(host) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAutoFillBackground(false);
        setWindowOpacity(1.0);
    }
protected:
    void paintEvent(QPaintEvent *e) override;
private:
    VideoPreview *m_host;
};

}

void TopLevelSubtitleOverlay::paintEvent(QPaintEvent *e) {
    Q_UNUSED(e)
    if (!m_host) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    m_host->renderHardwareOverlay(p);
}

// Top-level floating volume pill. Must be a real window (not a child):
// in HW mode the video is a native D3D surface and DWM always composites it
// above alien child widgets — only a top-level window can float over it.
// The card look (popover bg + hairline) is styled inline in refreshChrome().
class VolumePopup : public QWidget {
public:
    explicit VolumePopup(QWidget *host)
        : QWidget(host, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAutoFillBackground(false);
        setObjectName(QStringLiteral("volumePopup"));
    }
};

// Top-level floating timecode pill for the scrubber. Must be a real window
// (not a child): in HW mode QVideoWidget is a native D3D surface and DWM
// always composites it above alien child widgets.
class HoverTimePopup : public QWidget {
public:
    explicit HoverTimePopup(QWidget *host)
        : QWidget(host, Qt::Tool | Qt::FramelessWindowHint
                      | Qt::WindowTransparentForInput
                      | Qt::WindowDoesNotAcceptFocus
                      | Qt::NoDropShadowWindowHint) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAutoFillBackground(false);
        setObjectName(QStringLiteral("hoverTimePopup"));
    }
};

// Custom scrubber for the preview (replaces QSlider#yumuProgress): a quiet
// 4px hairline at rest that grows toward the pointer on hover via an
// interruptible spring (retargeted from the current presentation value —
// never a fixed-duration easing), draws one tick per subtitle start for
// wayfinding, and scrubs 1:1 with the pointer. Painted from UiTheme tokens
// only, per docs/APPLE_DESIGN.md. No Q_OBJECT (moc-free callback style,
// matching SpringChannel).
class ScrubberBar : public QWidget {
public:
    // Callbacks into VideoPreview (all null-safe).
    struct Hooks {
        std::function<void()>          scrubStarted;
        std::function<void(qreal)>     scrubMoved;      // preview while dragging
        std::function<void(qreal)>     scrubCommitted;  // final position
        std::function<void(qreal,bool)> hoverChanged;   // norm + on/off
        std::function<void(int)>       stepRequested;   // keyboard, ±ms
    } hooks;

    explicit ScrubberBar(QWidget *parent) : QWidget(parent) {
        setFixedHeight(22);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    void setValue(qreal v) {
        v = qBound(0.0, v, 1.0);
        if (m_scrubbing) return;                         // keep 1:1 with pointer
        if (qFuzzyCompare(m_value + 1.0, v + 1.0)) return;
        m_value = v;
        update();
    }
    qreal value() const { return m_value; }
    void setCues(const QVector<qreal> &cues) { if (m_cues == cues) return; m_cues = cues; update(); }
    bool isScrubbing() const { return m_scrubbing; }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal trackY = height() / 2.0;
        // Track breathes with hover/scrub: 4px hairline → 7px target-sized rail.
        const qreal th = 4.0 + 3.0 * m_expand;
        const QRectF track(3.0, trackY - th / 2.0, qMax(0.0, width() - 6.0), th);
        const qreal playX = track.left() + m_value * track.width();
        p.setPen(Qt::NoPen);
        p.setBrush(UiTheme::trackFill());
        p.drawRoundedRect(track, th / 2.0, th / 2.0);
        if (m_value > 0.0) {
            p.setBrush(UiTheme::accent());
            p.drawRoundedRect(QRectF(track.left(), trackY - th / 2.0, playX - track.left(), th), th / 2.0, th / 2.0);
        }
        // Subtitle cue ticks sit above both halves; slightly brighter as the
        // track grows (they preview "what's ahead"). theme-tuned hairline
        // colour keeps them visible over both trackFill and accent.
        if (!m_cues.isEmpty() && track.width() > 0) {
            QColor tick = UiTheme::border();
            tick.setAlpha(m_expand > 0.5 ? 210 : 150);
            p.setBrush(tick);
            for (qreal t : m_cues) {
                const qreal x = track.left() + t * track.width() - 1.0;
                p.drawRoundedRect(QRectF(x, trackY - th / 2.0 - 1.0, 2.0, th + 2.0), 1.0, 1.0);
            }
        }
        // Handle only appears with the grown track — the affordance follows
        // the pointer's arrival, not the value.
        if (m_expand > 0.05) {
            p.setPen(QPen(UiTheme::border(), 1.0));
            p.setBrush(UiTheme::popoverBg());
            const qreal d = 8.0 + 6.0 * m_expand;
            p.drawEllipse(QPointF(qBound(track.left(), playX, track.right()), trackY), d / 2.0, d / 2.0);
        }
        if (hasFocus()) {   // keyboard-focus edge per docs/APPLE_DESIGN.md
            QColor ring = UiTheme::accent();
            ring.setAlpha(120);
            p.setPen(QPen(ring, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 7, 7);
        }
    }
    void enterEvent(QEnterEvent *e) override { m_hovering = true; retargetExpand(); QWidget::enterEvent(e); }
    void leaveEvent(QEvent *e) override { m_hovering = false; retargetExpand(); if (hooks.hoverChanged) hooks.hoverChanged(m_value, false); QWidget::leaveEvent(e); }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton) { e->ignore(); return; }
        m_scrubbing = true;
        if (hooks.scrubStarted) hooks.scrubStarted();
        const qreal norm = normAt(e->position().x());
        m_value = norm;
        if (hooks.scrubMoved) hooks.scrubMoved(norm);
        update();
        e->accept();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        const qreal norm = normAt(e->position().x());
        if (m_scrubbing) {
            m_value = norm;
            if (hooks.scrubMoved) hooks.scrubMoved(norm);
            update();
            e->accept();
            return;
        }
        if (hooks.hoverChanged) hooks.hoverChanged(norm, true);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && m_scrubbing) {
            m_scrubbing = false;
            const qreal norm = normAt(e->position().x());
            m_value = norm;
            if (hooks.scrubCommitted) hooks.scrubCommitted(norm);
            update();
            e->accept();
        }
    }
    // Double-click: one press already seeks; swallow the second so a stray
    // double-click cannot jump twice.
    void mouseDoubleClickEvent(QMouseEvent *e) override { e->accept(); }
    void keyPressEvent(QKeyEvent *e) override {
        if (e->key() == Qt::Key_Left)  { if (hooks.stepRequested) hooks.stepRequested(-5000); e->accept(); return; }
        if (e->key() == Qt::Key_Right) { if (hooks.stepRequested) hooks.stepRequested(5000);  e->accept(); return; }
        QWidget::keyPressEvent(e);
    }

private:
    qreal normAt(qreal x) const {
        const qreal w = qMax(1.0, width() - 6.0);   // mirrors paintEvent's 3px insets
        return qBound(0.0, (x - 3.0) / w, 1.0);
    }
    void retargetExpand() {
        const qreal target = (m_hovering || m_scrubbing) ? 1.0 : 0.0;
        if (!playerAnimationsEnabled()) { m_expand = target; update(); return; }
        if (!m_expandSpring) {
            m_expandSpring = new Spring::SpringChannel(this);
            m_expandSpring->onUpdate = [this](qreal v) { m_expand = qBound(0.0, v, 1.0); update(); };
        }
        // Interruptible by design: re-targets from the live value + velocity.
        m_expandSpring->configure(m_expand, target, 0.28, 1.0);
    }

    bool m_hovering = false;
    bool m_scrubbing = false;
    qreal m_value = 0.0;
    qreal m_expand = 0.0;
    QVector<qreal> m_cues;
    Spring::SpringChannel *m_expandSpring = nullptr;
};

QString VideoPreview::hardwareEnvValue(bool enabled) {
    return enabled ? QStringLiteral("d3d11va,d3d12va,dxva2")
                   : QStringLiteral(",");
}

void VideoPreview::applyHardwareDecodePreference() {
    if (m_hardwarePreview) {
        const QByteArray hw = hardwareEnvValue(true).toUtf8();
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", hw);
        qputenv("QT_DISABLE_HW_TEXTURES_CONVERSION", "0");
        qDebug() << "[VideoPreview] HW ON QT_FFMPEG_DECODING_HW_DEVICE_TYPES=" << hw;
    } else {
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
        qputenv("QT_DISABLE_HW_TEXTURES_CONVERSION", "1");
        qDebug() << "[VideoPreview] HW OFF - force CPU SW decode (QT_FFMPEG_DECODING_HW_DEVICE_TYPES=,)";
    }
    qputenv("QT_FFMPEG_HW_ALLOW_PROFILE_MISMATCH", "0");
    m_hardwareDecodeActive = m_hardwarePreview;
}

QString VideoPreview::hardwareDecoderName() const {
    if (!m_hardwarePreview) return tr("CPU 解碼");
    if (HardwareProbe::hasNvidiaGpuQuick()) return tr("GPU 解碼 (NVIDIA d3d11va/cuda)");
    if (HardwareProbe::vulkanRuntimeQuick()) return tr("GPU 解碼 (d3d11va/dxva2)");
    return tr("GPU 解碼 (d3d11va)");
}

QString VideoPreview::hardwareStatusText() const {
    if (!m_hardwarePreview) return tr("當前: CPU 解碼");
    if (!m_currentMediaPath.isEmpty() && m_videoResolution.isValid())
        return tr("當前: %1 已啟用").arg(hardwareDecoderName());
    return tr("當前: %1 (待載入影片後生效)").arg(hardwareDecoderName());
}

void VideoPreview::verifyHardwareDecode(const QVideoFrame &frame) {
    Q_UNUSED(frame);
    m_hardwareDecodeActive = m_hardwarePreview;
}

VideoPreview::VideoPreview(QWidget *parent) : QWidget(parent) {
    setFocusPolicy(Qt::ClickFocus);
    m_hardwarePreview = AppConfig::instance().preview.hardwarePreview;
    m_subtitleStyle = SubtitleStyle();
    m_hasSubtitleStyle = true;

    m_player  = new QMediaPlayer(this);
    m_audio   = new QAudioOutput(this);
    m_player->setAudioOutput(m_audio);
    m_volume  = qBound(0.0f, AppConfig::instance().preview.volume, 1.0f);
    m_muted   = AppConfig::instance().preview.muted;
    m_audio->setVolume(m_muted ? 0.0f : m_volume);
    m_audio->setMuted(m_muted);

    m_videoWidget = new QVideoWidget(this);
    m_videoWidget->setAspectRatioMode(Qt::KeepAspectRatio);
    m_videoWidget->setMouseTracking(true);
    m_videoWidget->hide();
    m_topLevelOverlay = new TopLevelSubtitleOverlay(this);
    m_topLevelOverlay->hide();

    applyHardwareDecodePreference();
    m_player->setVideoOutput(m_videoWidget);
    if (QVideoSink *sink = m_videoWidget->videoSink()) {
        connect(sink, &QVideoSink::videoFrameChanged, this, &VideoPreview::onSinkFrame, Qt::UniqueConnection);
    }
    installVideoSurfaceFilters();
    applyHardwareMode();

    m_scrubClock.start();
    m_seekTimer = new QTimer(this);
    m_seekTimer->setSingleShot(true);
    connect(m_seekTimer, &QTimer::timeout, this, &VideoPreview::onSeekTimerTimeout);

    m_bar = new ScrubberBar(this);
    m_bar->setObjectName(QStringLiteral("yumuScrubber"));

    // Pill-backed glyph button: silent at rest, a soft tint appears on hover
    // and deepens on press — feedback on pointer-down, never on release.
    m_playBtn = new QPushButton(this);
    m_playBtn->setObjectName(QStringLiteral("playBtn"));
    m_playBtn->setFixedSize(36, 30);
    m_playBtn->setIconSize(QSize(16, 16));
    m_playBtn->setFlat(true);
    m_playBtn->setCursor(Qt::PointingHandCursor);
    m_playBtn->setToolTip(tr("播放 / 暫停 (Space)"));
    m_playBtn->setAccessibleName(tr("播放 / 暫停 (Space)"));

    m_timeLabel = new QLabel("00:00 / 00:00", this);
    m_timeLabel->setMinimumWidth(90);
    m_timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // Wayfinding: always show elapsed / total (TimeFmt gives integral ms math).
    m_timeLabel->setVisible(true);

    m_hoverPopup = new HoverTimePopup(this);
    m_hoverLabel = new QLabel(m_hoverPopup);
    m_hoverLabel->setAlignment(Qt::AlignCenter);
    m_hoverLabel->setFixedHeight(24);
    m_hoverLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto *hoverLay = new QHBoxLayout(m_hoverPopup);
    hoverLay->setContentsMargins(0, 0, 0, 0);
    hoverLay->setSpacing(0);
    hoverLay->addWidget(m_hoverLabel);
    m_hoverPopup->hide();

    // Volume: the speaker button toggles mute; hovering it reveals a
    // horizontal pill (slider + percent) anchored above it, and the wheel
    // over the button adjusts volume in 5% steps without ever opening it.
    m_muteBtn = new QPushButton(this);
    m_muteBtn->setObjectName(QStringLiteral("muteBtn"));
    m_muteBtn->setFixedSize(32, 30);
    m_muteBtn->setIconSize(QSize(16, 16));
    m_muteBtn->setFlat(true);
    m_muteBtn->setCursor(Qt::PointingHandCursor);
    m_muteBtn->setToolTip(tr("靜音 / 取消靜音"));
    m_muteBtn->setAccessibleName(tr("靜音 / 取消靜音"));

    m_volumePopup = new VolumePopup(this);
    m_volumeSlider = new QSlider(Qt::Horizontal, m_volumePopup);
    m_volumeSlider->setObjectName(QStringLiteral("yumuVolume"));
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(qRound(m_volume * 100));
    m_volumeSlider->setPageStep(10);
    m_volumeSlider->setSingleStep(5);
    m_volumeSlider->setTickPosition(QSlider::NoTicks);
    m_volumeSlider->setToolTip(tr("音量"));
    m_volumeSlider->setAttribute(Qt::WA_Hover, true);
    m_volumeReadout = new QLabel(m_volumePopup);
    m_volumeReadout->setFixedWidth(36);
    m_volumeReadout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_volumeReadout->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *popLay = new QHBoxLayout(m_volumePopup);
    popLay->setContentsMargins(10, 6, 10, 6);
    popLay->setSpacing(6);
    popLay->addWidget(m_volumeSlider, 1);
    popLay->addWidget(m_volumeReadout);
    m_volumePopup->hide();
    m_muteBtn->setAttribute(Qt::WA_Hover, true);

    m_volumeHideTimer = new QTimer(this);
    m_volumeHideTimer->setSingleShot(true);
    m_volumeHideTimer->setInterval(1400);
    connect(m_volumeHideTimer, &QTimer::timeout, this, [this] {
        if (m_volumeHovering) return;
        if (!m_volumePopup || m_volumePopup->isHidden()) return;
        if (m_volumeSlider && m_volumeSlider->isSliderDown()) return;
        const QPoint cur = QCursor::pos();
        if (m_volumePopup->geometry().contains(cur)) return;
        if (m_muteBtn && !m_muteBtn->isHidden()) {
            const QRect mg(m_muteBtn->mapToGlobal(QPoint(0, 0)), m_muteBtn->size());
            if (mg.adjusted(-6, -6, 6, 6).contains(cur)) return;
        }
        m_volumePopup->hide();
    });

    updateMuteButtonIcon();

    refreshChrome();

    auto *controls = new QHBoxLayout;
    controls->addWidget(m_playBtn);
    controls->addWidget(m_bar, 1);
    controls->addWidget(m_timeLabel);
    controls->addSpacing(6);
    controls->addWidget(m_muteBtn);
    controls->setSpacing(10);
    controls->setContentsMargins(8, 4, 8, 4);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addStretch(1);
    root->addLayout(controls);
    root->setSpacing(4);

    connect(m_playBtn, &QPushButton::clicked,  this, &VideoPreview::onPlayPause);
    connect(m_volumeSlider, &QSlider::valueChanged, this, &VideoPreview::onVolumeSliderChanged);
    connect(m_muteBtn, &QPushButton::clicked, this, &VideoPreview::onMuteToggled);
    connect(m_volumeSlider, &QSlider::sliderPressed, this, [this] {
        if (m_volumeHideTimer) m_volumeHideTimer->stop();
        m_volumeHovering = true;
    });
    connect(m_volumeSlider, &QSlider::sliderReleased, this, [this] {
        m_volumeHovering = false;
        scheduleVolumeHide();
    });
    // Scrubber hooks: press/move/release feed the frame-paced ScrubCoalescer so
    // UI stays 1:1 while decoder seeks are coalesced and paused during drag.
    m_bar->hooks.scrubStarted = [this] {
        beginScrub();
        if (m_player->duration() > 0 && m_hoverPopup) {
            updateHoverPopupGeometry(m_bar->value());
            if (!m_hoverPopup->isVisible()) {
                m_hoverPopup->show();
                m_hoverPopup->raise();
            }
        }
    };
    m_bar->hooks.scrubMoved = [this](qreal norm) { onScrubMoved(norm); };
    m_bar->hooks.scrubCommitted = [this](qreal norm) {
        onScrubCommitted(norm);
        if (m_hoverPopup && m_bar && !m_bar->underMouse()) {
            m_hovering = false;
            m_hoverPopup->hide();
        }
    };
    m_bar->hooks.hoverChanged = [this](qreal norm, bool on) { onScrubHover(norm, on); };
    m_bar->hooks.stepRequested = [this](int deltaMs) {
        if (m_player->duration() > 0) applyPosition(m_player->position() + deltaMs);
    };
    connect(m_player,  &QMediaPlayer::positionChanged, this, &VideoPreview::onPositionChanged);
    connect(m_player,  &QMediaPlayer::durationChanged, this, &VideoPreview::onDurationChanged);
    connect(m_player,  &QMediaPlayer::playbackStateChanged, this, &VideoPreview::onPlayerStateChanged);
    connect(m_player,  &QMediaPlayer::metaDataChanged, this, &VideoPreview::handleMediaMeta);
    connect(m_player, &QMediaPlayer::errorOccurred, this, &VideoPreview::onPlayerErrorOccurred);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, &VideoPreview::onPlayerMediaStatusChanged);

    m_muteBtn->installEventFilter(this);
    m_volumePopup->installEventFilter(this);
    m_volumeSlider->installEventFilter(this);
    setMouseTracking(true);
}

VideoPreview::~VideoPreview() {
    if (m_hoverPopup) {
        m_hoverPopup->hide();
        m_hoverPopup->deleteLater();
        m_hoverPopup = nullptr;
    }
    if (m_volumePopup) {
        m_volumePopup->hide();
        m_volumePopup->deleteLater();
        m_volumePopup = nullptr;
    }
    if (m_topLevelOverlay) {
        m_topLevelOverlay->hide();
        m_topLevelOverlay->deleteLater();
        m_topLevelOverlay = nullptr;
    }
    // In-flight conversions hold only a QPointer to us; their results are
    // dropped once this object is gone.
    if (window()) window()->removeEventFilter(this);
}

// ── Frame pipeline & scrub pacing ────────────────────────────────────────
// QVideoWidget renders both CPU and GPU decoded frames via QRhi/D3D11 shaders
// without CPU QImage readback. onSinkFrame tracks resolution + paces coalesced
// scrub seeks as each decoded frame arrives.

void VideoPreview::onSinkFrame(const QVideoFrame &frame) {
    if (!frame.isValid()) return;
    if (!m_hasReceivedFrame) {
        m_hasReceivedFrame = true;
        m_lastErrorText.clear();
        update();
    }
    const QSize sz = frame.size();
    if (sz.isValid() && !sz.isEmpty() && sz != m_videoResolution) {
        m_videoResolution = sz;
        invalidateLayoutCache();
        m_overlayDirty = true;
        updateVideoWidgetGeometry();
        updateTopLevelOverlayGeometry();
    }
    verifyHardwareDecode(frame);
    if (m_scrubCoalescer.isInFlight()) {
        const qint64 now = m_scrubClock.elapsed();
        if (auto nextPos = m_scrubCoalescer.onFrameArrived(now)) {
            dispatchSeek(*nextPos);
        }
        armSeekTimer();
    }
}

void VideoPreview::dispatchSeek(qint64 posMs) {
    if (!m_player) return;
    m_player->setPosition(posMs);
}

void VideoPreview::armSeekTimer() {
    if (!m_seekTimer) return;
    const qint64 delay = m_scrubCoalescer.nextDelayMs(m_scrubClock.elapsed());
    if (delay > 0) {
        m_seekTimer->start(int(delay));
    } else {
        m_seekTimer->stop();
    }
}

void VideoPreview::onSeekTimerTimeout() {
    const qint64 now = m_scrubClock.elapsed();
    if (auto nextPos = m_scrubCoalescer.onTimerTick(now)) {
        dispatchSeek(*nextPos);
    }
    armSeekTimer();
}

void VideoPreview::updateTimeLabel(qint64 posMs, qint64 durMs) {
    if (!m_timeLabel) return;
    const qint64 posSec = qMax<qint64>(0, posMs) / 1000;
    const qint64 durSec = qMax<qint64>(0, durMs) / 1000;
    if (posSec == m_lastTimeLabelSec && durSec == m_lastTimeLabelDurSec) return;
    m_lastTimeLabelSec = posSec;
    m_lastTimeLabelDurSec = durSec;
    m_timeLabel->setText(TimeFmt::formatClock(posMs) + " / " + TimeFmt::formatClock(durMs));
}

void VideoPreview::installVideoSurfaceFilters() {
    if (!m_videoWidget) return;
    m_videoWidget->installEventFilter(this);
    m_videoWidget->setMouseTracking(true);
    const auto children = m_videoWidget->findChildren<QObject *>();
    for (QObject *child : children) {
        child->installEventFilter(this);
        if (auto *w = qobject_cast<QWidget *>(child)) {
            w->setMouseTracking(true);
        }
    }
}

bool VideoPreview::isVideoSurfaceObject(const QObject *obj) const {
    if (!obj || !m_videoWidget) return false;
    for (const QObject *cur = obj; cur; cur = cur->parent()) {
        if (cur == m_videoWidget) return true;
        if (cur == this) break;
    }
    return false;
}

// ── Mode switching / media lifecycle ─────────────────────────────────────

void VideoPreview::applyHardwareMode() {
    if (m_player && m_videoWidget) {
        m_videoWidget->setAspectRatioMode(Qt::KeepAspectRatio);
        m_player->setVideoOutput(m_videoWidget);
        if (QVideoSink *sink = m_videoWidget->videoSink()) {
            connect(sink, &QVideoSink::videoFrameChanged, this, &VideoPreview::onSinkFrame, Qt::UniqueConnection);
        }
        installVideoSurfaceFilters();
    }
    const bool showVideo = isVisible() && !m_currentMediaPath.isEmpty();
    if (m_videoWidget) {
        if (showVideo) updateVideoWidgetGeometry();
        else m_videoWidget->hide();
    }
    if (m_topLevelOverlay) {
        if (showVideo) updateTopLevelOverlayGeometry();
        else m_topLevelOverlay->hide();
    }
    updateVolumeGeometry();
    if (m_hoverPopup && m_hoverPopup->isVisible()) {
        updateHoverPopupGeometry(m_hoverNorm);
    }
    invalidateLayoutCache();
    m_overlayDirty = true;
    update();
    requestOverlayUpdate(true);
    AppConfig::instance().preview.hardwarePreview = m_hardwarePreview;
}

void VideoPreview::updateVideoWidgetGeometry() {
    if (!m_videoWidget) return;
    if (!isVisible() || m_currentMediaPath.isEmpty()) {
        m_videoWidget->hide();
        if (m_topLevelOverlay) m_topLevelOverlay->hide();
        return;
    }
    const QRect vr = fittedVideoRect();
    if (!vr.isValid() || vr.width() <= 0 || vr.height() <= 0) return;
    if (m_videoWidget->geometry() != vr) m_videoWidget->setGeometry(vr);
    if (!m_videoWidget->isVisible()) {
        m_videoWidget->show();
        m_videoWidget->raise();
    }
    updateTopLevelOverlayGeometry();
}

void VideoPreview::updateTopLevelOverlayGeometry() {
    if (!m_topLevelOverlay) return;
    if (!isVisible() || m_currentMediaPath.isEmpty() || (window() && window()->isMinimized())) {
        if (m_topLevelOverlay->isVisible()) m_topLevelOverlay->hide();
        return;
    }
    const QRect vr = fittedVideoRect();
    if (!vr.isValid() || vr.width() <= 0 || vr.height() <= 0) {
        return;
    }
    const QPoint globalTopLeft = mapToGlobal(vr.topLeft());
    const QRect target(globalTopLeft, vr.size());
    if (m_topLevelOverlay->geometry() != target) {
        m_topLevelOverlay->setGeometry(target);
    }
    if (!m_topLevelOverlay->isVisible()) {
        m_topLevelOverlay->show();
        m_topLevelOverlay->raise();
    }
}

void VideoPreview::requestOverlayUpdate(bool force) {
    Q_UNUSED(force)
    m_overlayDirty = true;
    if (!m_topLevelOverlay || !isVisible() || m_currentMediaPath.isEmpty()) return;
    if (!m_topLevelOverlay->isVisible()) {
        updateTopLevelOverlayGeometry();
    }
    if (m_topLevelOverlay->isVisible()) {
        m_topLevelOverlay->update();
    }
}

void VideoPreview::recreatePlayer(bool preservePosition) {
    qint64 pos = (preservePosition && m_player) ? m_player->position() : 0;
    QMediaPlayer::PlaybackState st = (preservePosition && m_player)
        ? m_player->playbackState()
        : QMediaPlayer::StoppedState;
    QString src = m_currentMediaPath;
    if (m_seekTimer) m_seekTimer->stop();
    m_scrubCoalescer.reset();
    m_hasReceivedFrame = false;
    m_lastErrorText.clear();
    m_lastTimeLabelSec = -1;
    m_lastTimeLabelDurSec = -1;
    // disconnect and release old player + audio
    if (m_player) {
        disconnect(m_player, nullptr, this, nullptr);
        m_player->setVideoOutput(nullptr);
        m_player->setAudioOutput(nullptr);
        m_player->setSource(QUrl());
        m_player->deleteLater();
    }
    if (m_audio) {
        m_audio->deleteLater();
        m_audio = nullptr;
    }
    m_player = new QMediaPlayer(this);
    m_audio = new QAudioOutput(this);
    m_player->setAudioOutput(m_audio);
    m_audio->setVolume(m_muted ? 0.0f : m_volume);
    m_audio->setMuted(m_muted);
    connect(m_player,  &QMediaPlayer::positionChanged, this, &VideoPreview::onPositionChanged);
    connect(m_player,  &QMediaPlayer::durationChanged, this, &VideoPreview::onDurationChanged);
    connect(m_player,  &QMediaPlayer::playbackStateChanged, this, &VideoPreview::onPlayerStateChanged);
    connect(m_player,  &QMediaPlayer::metaDataChanged, this, &VideoPreview::handleMediaMeta);
    connect(m_player, &QMediaPlayer::errorOccurred, this, &VideoPreview::onPlayerErrorOccurred);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, &VideoPreview::onPlayerMediaStatusChanged);
    m_player->setVideoOutput(m_videoWidget);
    if (m_videoWidget) {
        if (QVideoSink *sink = m_videoWidget->videoSink()) {
            connect(sink, &QVideoSink::videoFrameChanged, this, &VideoPreview::onSinkFrame, Qt::UniqueConnection);
        }
        installVideoSurfaceFilters();
    }
    if (!src.isEmpty()) {
        m_currentMediaPath = src;
        m_pendingSeekMs = pos;
        m_pendingAutoPlay = (st == QMediaPlayer::PlayingState);
        m_player->setSource(QUrl::fromLocalFile(src));
        m_player->pause();
    }
}

void VideoPreview::handleMediaMeta() {
    QVariant res = m_player->metaData().value(QMediaMetaData::Resolution);
    if (res.isValid() && res.canConvert<QSize>()) {
        QSize sz = res.value<QSize>();
        if (sz.isValid() && !sz.isEmpty() && sz != m_videoResolution) {
            m_videoResolution = sz;
            invalidateLayoutCache();
            m_overlayDirty = true;
            update();
            updateVideoWidgetGeometry();
            requestOverlayUpdate(true);
        }
    }
    if (m_pendingSeekMs >= 0 && m_player->duration() > 0) {
        qint64 target = qBound<qint64>(0, m_pendingSeekMs, m_player->duration());
        m_player->setPosition(target);
        m_pendingSeekMs = -1;
        if (m_pendingAutoPlay) {
            m_player->play();
            m_pendingAutoPlay = false;
        }
    }
}

void VideoPreview::reloadCurrentMedia(bool preservePosition) {
    if (m_currentMediaPath.isEmpty()) return;
    qint64 pos = preservePosition ? m_player->position() : 0;
    bool wasPlaying = preservePosition && m_player->playbackState() == QMediaPlayer::PlayingState;
    m_hasReceivedFrame = false;
    m_lastErrorText.clear();
    m_videoResolution = QSize();
    invalidateLayoutCache();
    m_overlayDirty = true;
    m_pendingSeekMs = pos;
    m_pendingAutoPlay = wasPlaying;
    m_hardwareErrorNotified = false;
    recreatePlayer(preservePosition);
    updateVideoWidgetGeometry();
    update();
}

void VideoPreview::setHardwarePreview(bool enabled) {
    if (m_hardwarePreview == enabled) return;
    m_hardwarePreview = enabled;
    AppConfig::instance().preview.hardwarePreview = enabled;
    AppConfig::instance().save();
    applyHardwareDecodePreference();
    // HW switching requires a player rebuild for the new QT_FFMPEG env to take effect
    reloadCurrentMedia(true);
    applyHardwareMode();
    update();
    requestOverlayUpdate(true);
}

// ── Chrome (control bar) ─────────────────────────────────────────────────

void VideoPreview::refreshChrome() {
    // Theme-aware inline fallback styles (mirrors uitheme QSS for resilience).
    // Play / mute: quiet glyph buttons — a soft pill materializes on hover
    // and deepens on press (feedback lands on pointer-down).
    const QString btnBase = QStringLiteral(
        "QPushButton#%1 { background: transparent; border: none; border-radius: 7px; color:%2; }"
        "QPushButton#%1:hover { background: %3; }"
        "QPushButton#%1:pressed { background: %4; }");
    const QString accentTint = UiTheme::accentTint();
    const QString accentTintStrong = UiTheme::accentTintStrong();
    m_playBtn->setStyleSheet(btnBase.arg(QStringLiteral("playBtn"),
                                          UiTheme::hex(UiTheme::text()), accentTint, accentTintStrong));
    m_muteBtn->setStyleSheet(btnBase.arg(QStringLiteral("muteBtn"),
                                         UiTheme::hex(UiTheme::text()), accentTint, accentTintStrong));

    m_timeLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-family: monospace; background: transparent;")
            .arg(UiTheme::hex(UiTheme::textSecond())));

    // Volume pill (horizontal QSlider): sub-page is the filled part from the
    // quiet end (left), accent as it gets louder.
    const QString volTrack = UiTheme::hex(UiTheme::border());
    m_volumeSlider->setStyleSheet(
        QStringLiteral("QSlider#yumuVolume::groove:horizontal {height:4px; border-radius:2px; background:%1;}"
            "QSlider#yumuVolume::sub-page:horizontal {background:%2; border-radius:2px;}"
            "QSlider#yumuVolume::add-page:horizontal {background:%1; border-radius:2px;}"
            "QSlider#yumuVolume::handle:horizontal {width:12px; height:12px; margin:-4px 0; background:%3; border:1px solid %4; border-radius:6px;}")
            .arg(volTrack, UiTheme::hex(UiTheme::accent()), UiTheme::hex(UiTheme::panelBg()),
                 UiTheme::hex(UiTheme::inputBorder())));
    // Volume card: popover material over the native video surface.
    if (m_volumePopup) {
        m_volumePopup->setStyleSheet(
            QStringLiteral("QWidget#volumePopup { background: %1; border: 1px solid %2; border-radius: 8px; }")
                .arg(UiTheme::popoverBg().name(QColor::HexArgb), UiTheme::hairline()));
    }
    if (m_volumeReadout) {
        m_volumeReadout->setStyleSheet(
            QStringLiteral("color: %1; font-size: 11px; font-family: monospace; background: transparent; border: none;")
                .arg(UiTheme::hex(UiTheme::textSecond())));
    }

    updateMuteButtonIcon();
    m_playBtn->setIcon(UiIcon::glyph(m_player && m_player->playbackState() == QMediaPlayer::PlayingState
                                         ? UiIcon::Glyph::PauseFill : UiIcon::Glyph::PlayFill,
                                     UiTheme::text()));

    m_hoverLabel->setStyleSheet(
        QStringLiteral("background: %1;"
                       "color: %2;"
                       "padding: 4px 8px;"
                       "border-radius: 4px;"
                       "font-size: 12px;"
                       "font-family: monospace;")
            .arg(UiTheme::popoverBg().name(QColor::HexArgb),
                 UiTheme::hex(UiTheme::accent())));
}

void VideoPreview::onThemeChanged() { refreshChrome(); update(); requestOverlayUpdate(true); }

void VideoPreview::updateVolumeGeometry() {
    if (!m_volumePopup || !m_muteBtn) return;
    if (!isVisible()) return;
    // Horizontal pill: slider + % readout, hugging above the mute button.
    static constexpr int kPopW = 172;
    static constexpr int kPopH = 36;
    m_volumePopup->setFixedSize(kPopW, kPopH);
    const QRect btn = m_muteBtn->geometry();
    int x = btn.center().x() - kPopW / 2;
    int y = btn.top() - 8 - kPopH;
    x = qBound(8, x, qMax(8, width() - kPopW - 8));
    y = qMax(8, y);
    QPoint global = mapToGlobal(QPoint(x, y));
    if (QScreen *sc = QGuiApplication::screenAt(mapToGlobal(btn.center()))) {
        const QRect avail = sc->availableGeometry();
        if (global.x() + kPopW > avail.right()) global.setX(avail.right() - kPopW);
        if (global.x() < avail.left()) global.setX(avail.left());
        if (global.y() < avail.top()) global.setY(avail.top());
    }
    m_volumePopup->move(global);
    if (!m_volumePopup->isHidden()) m_volumePopup->raise();
}

void VideoPreview::updateHoverPopupGeometry(qreal norm) {
    if (!m_hoverPopup || !m_hoverLabel || !m_bar) return;
    if (!isVisible()) return;
    const int textLen = m_hoverLabel->text().size();
    if (!m_hoverPopupCachedSize.isValid() || textLen != m_hoverPopupTextLen) {
        m_hoverLabel->adjustSize();
        m_hoverPopupCachedSize = m_hoverPopup->sizeHint();
        m_hoverPopupTextLen = textLen;
        if (!m_hoverPopupCachedSize.isValid() || m_hoverPopupCachedSize.isEmpty()) return;
        m_hoverPopup->resize(m_hoverPopupCachedSize);
    }
    const QSize sz = m_hoverPopupCachedSize;
    const qreal clamped = qBound(0.0, norm, 1.0);
    const int x = m_bar->x() + int(clamped * m_bar->width());
    int labelX = x - sz.width() / 2;
    labelX = qBound(0, labelX, qMax(0, width() - sz.width()));
    const int labelY = m_bar->y() - sz.height() - 6;
    QPoint global = mapToGlobal(QPoint(labelX, labelY));
    if (QScreen *sc = QGuiApplication::screenAt(mapToGlobal(m_bar->geometry().center()))) {
        const QRect avail = sc->availableGeometry();
        if (global.x() + sz.width() > avail.right()) global.setX(avail.right() - sz.width());
        if (global.x() < avail.left()) global.setX(avail.left());
        if (global.y() < avail.top()) global.setY(avail.top());
    }
    if (m_hoverPopup->pos() != global) {
        m_hoverPopup->move(global);
    }
}

void VideoPreview::showVolumeSlider() {
    if (!m_volumePopup) return;
    if (m_volumeHideTimer) m_volumeHideTimer->stop();
    m_volumeHovering = true;
    updateVolumeGeometry();
    m_volumePopup->show();
    m_volumePopup->raise();
}

void VideoPreview::scheduleVolumeHide() {
    m_volumeHovering = false;
    if (m_volumeHideTimer && !m_volumeHideTimer->isActive())
        m_volumeHideTimer->start();
}

bool VideoPreview::eventFilter(QObject *obj, QEvent *e) {
    if (obj == m_muteBtn) {
        if (e->type() == QEvent::Enter || e->type() == QEvent::HoverEnter) {
            showVolumeSlider();
            return false;
        }
        if (e->type() == QEvent::Leave || e->type() == QEvent::HoverLeave) {
            scheduleVolumeHide();
            return false;
        }
        // Direct manipulation: wheel over the speaker steps volume in 5%
        // increments without ever opening the pill; the pill refreshes its
        // own auto-hide timer so the readout stays long enough to read.
        if (e->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent*>(e);
            const int dy = we->angleDelta().y();
            if (dy != 0) {
                const int cur = qRound((m_muted ? 0.0f : m_volume) * 100.0f);
                m_volumeSlider->setValue(qBound(0, cur + (dy > 0 ? 5 : -5), 100));
                showVolumeSlider();
                scheduleVolumeHide();
            }
            we->accept();
            return true;
        }
    }
    if (obj == m_volumePopup || obj == m_volumeSlider) {
        if (e->type() == QEvent::Enter || e->type() == QEvent::HoverEnter) {
            if (m_volumeHideTimer) m_volumeHideTimer->stop();
            m_volumeHovering = true;
            return false;
        }
        if (e->type() == QEvent::Leave || e->type() == QEvent::HoverLeave) {
            scheduleVolumeHide();
            return false;
        }
    }
    // Forward mouse events from QVideoWidget and its internal native surface child
    if (obj == m_videoWidget && e->type() == QEvent::ChildAdded) {
        auto *ce = static_cast<QChildEvent *>(e);
        if (QObject *child = ce->child()) {
            child->installEventFilter(this);
            if (auto *w = qobject_cast<QWidget *>(child)) {
                w->setMouseTracking(true);
            }
        }
        return false;
    }
    if (isVideoSurfaceObject(obj)) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            handleVideoMousePress(me, mapFromGlobal(me->globalPosition()));
            return me->isAccepted();
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(e);
            handleVideoMouseMove(me, mapFromGlobal(me->globalPosition()));
            return me->isAccepted();
        }
        case QEvent::MouseButtonRelease: {
            auto *me = static_cast<QMouseEvent *>(e);
            handleVideoMouseRelease(me, mapFromGlobal(me->globalPosition()));
            return me->isAccepted();
        }
        case QEvent::MouseButtonDblClick: {
            auto *me = static_cast<QMouseEvent *>(e);
            handleVideoDoubleClick(me, mapFromGlobal(me->globalPosition()));
            return me->isAccepted();
        }
        case QEvent::Leave:
            if (m_cursorOverSubtitle) {
                m_cursorOverSubtitle = false;
                unsetCursor();
                m_overlayDirty = true;
                requestOverlayUpdate(true);
            }
            return false;
        default:
            break;
        }
    }
    // Keep top-level overlays aligned when main window moves/resizes/minimizes
    if (obj == window()) {
        if (e->type() == QEvent::Move || e->type() == QEvent::Resize
            || e->type() == QEvent::WindowStateChange || e->type() == QEvent::Show
            || e->type() == QEvent::Hide) {
            updateTopLevelOverlayGeometry();
            updateVolumeGeometry();
            if (m_hoverPopup && m_hoverPopup->isVisible()) updateHoverPopupGeometry(m_hoverNorm);
        }
    }
    return QWidget::eventFilter(obj, e);
}

void VideoPreview::seekToNorm(qreal norm, bool commit) {
    if (m_player->duration() <= 0) return;
    m_hoverNorm = qBound(0.0, norm, 1.0);
    const qint64 posMs = qint64(m_hoverNorm * m_player->duration());
    m_hoverPosMs = posMs;
    m_hoverLabel->setText(TimeFmt::formatClock(posMs, true));
    if (m_hoverPopup && m_hoverPopup->isVisible())
        updateHoverPopupGeometry(m_hoverNorm);
    if (commit) {
        endScrub(posMs);
    } else {
        scrubTo(posMs);
    }
}

bool VideoPreview::applySnap(qreal &nx, qreal &ny) {
    m_snapX = false; m_snapY = false;
    constexpr qreal kThreshold = 0.025;
    QVector<qreal> xTargets { 0.5 };
    QVector<qreal> yTargets { 0.5 };
    const QRectF video = fittedVideoRect();
    const QRectF safe = safeFrameSafeRect(video);
    if (!safe.isEmpty() && video.width() > 1 && video.height() > 1) {
        xTargets << (safe.left() - video.left()) / video.width()
                 << (safe.right() - video.left()) / video.width();
        yTargets << (safe.top() - video.top()) / video.height()
                 << (safe.bottom() - video.top()) / video.height();
    }
    for (qreal t : xTargets) if (qAbs(nx - t) < kThreshold) { nx = t; m_snapX = true; m_snapGuideX = t; break; }
    for (qreal t : yTargets) if (qAbs(ny - t) < kThreshold) { ny = t; m_snapY = true; m_snapGuideY = t; break; }
    return m_snapX || m_snapY;
}

void VideoPreview::loadMedia(const QString &path) {
    m_currentMediaPath = path;
    if (m_seekTimer) m_seekTimer->stop();
    m_scrubCoalescer.reset();
    m_wasPlayingBeforeScrub = false;
    m_seeking = false;
    m_pendingSeekMs = -1; m_pendingAutoPlay = false; m_hardwareErrorNotified = false;
    m_hasReceivedFrame = false;
    m_lastErrorText.clear();
    m_lastTimeLabelSec = -1;
    m_lastTimeLabelDurSec = -1;
    m_videoResolution = QSize();
    m_lastSubtitleKey = -2;
    invalidateLayoutCache();
    m_overlayDirty = true;
    m_player->setSource(QUrl::fromLocalFile(path));
    m_player->pause();
    updateVideoWidgetGeometry();
    update();
}

void VideoPreview::setSafeFrame(int preset) {
    m_safePreset = preset;
    invalidateLayoutCache();
    m_overlayDirty = true;
    update(); requestOverlayUpdate(true);
}

void VideoPreview::setSubtitleStyle(const SubtitleStyle &style) {
    m_subtitleStyle = style; m_hasSubtitleStyle = true;
    invalidateLayoutCache(); m_overlayDirty = true; update(); requestOverlayUpdate(true);
}

void VideoPreview::setModel(SubtitleModel *model) {
    if (m_model == model) return;
    m_model = model;
    if (m_model) {
        m_subtitleStyle = m_model->style(); m_hasSubtitleStyle = true;
        connect(m_model, &SubtitleModel::entriesChanged, this, [this] {
            noteEntriesChanged();
        });
    }
    invalidateLayoutCache(); m_overlayDirty = true; update();
}

void VideoPreview::noteEntriesChanged() {
    m_entriesSorted = -1;   // revalidate on next lookup
    m_lastSubtitleKey = -2;
    refreshCueTicks();
    invalidateLayoutCache();
    m_overlayDirty = true;
    update();
    requestOverlayUpdate(true);
}

QRect VideoPreview::displayRect() const {
    int controlsTop = height();
    if (m_playBtn && m_playBtn->geometry().top() > 0)
        controlsTop = qMin(controlsTop, m_playBtn->geometry().top());
    if (m_bar && m_bar->geometry().top() > 0)
        controlsTop = qMin(controlsTop, m_bar->geometry().top());
    const int dispH = (controlsTop < height()) ? qMax(10, controlsTop - 4) : height();
    return QRect(0, 0, width(), dispH);
}

QRect VideoPreview::fittedVideoRect() const {
    const QRect area = displayRect();
    QSize res = m_videoResolution;
    if (!res.isValid() || res.isEmpty()) res = QSize(16, 9);
    if (area.width() <= 0 || area.height() <= 0) return area;
    const qreal videoAspect = qreal(res.width()) / qreal(res.height());
    const qreal widgetAspect = qreal(area.width()) / qreal(area.height());
    QSize scaled;
    if (videoAspect > widgetAspect) { scaled.setWidth(area.width()); scaled.setHeight(qMax(1, int(area.width() / videoAspect))); }
    else { scaled.setHeight(area.height()); scaled.setWidth(qMax(1, int(area.height() * videoAspect))); }
    return QRect(QPoint(area.x() + (area.width() - scaled.width()) / 2, area.y() + (area.height() - scaled.height()) / 2), scaled);
}

void VideoPreview::setSelectedRow(int row) {
    if (m_selectedRow == row) return;
    m_selectedRow = row; invalidateLayoutCache(); m_overlayDirty = true; update(); requestOverlayUpdate(true);
}

void VideoPreview::invalidateLayoutCache() { m_layoutDirty = true; }

// ── Subtitle lookup (O(log n) when entries are ordered by startMs) ───────

int VideoPreview::subtitleIndexAt(qint64 posMs) const {
    if (!m_model) return -1;
    const int n = m_model->rowCount();
    if (n == 0) return -1;

    if (m_entriesSorted < 0) {
        // One O(n) validation per entriesChanged; afterwards lookups stay O(log n).
        m_entriesSorted = 1;
        for (int i = 1; i < n; ++i) {
            if (m_model->entryAt(i).startMs < m_model->entryAt(i - 1).startMs) {
                m_entriesSorted = 0;
                break;
            }
        }
    }

    if (m_entriesSorted == 1) {
        int lo = 0, hi = n - 1, ans = -1;
        while (lo <= hi) {
            const int mid = (lo + hi) / 2;
            if (m_model->entryAt(mid).startMs <= posMs) { ans = mid; lo = mid + 1; }
            else hi = mid - 1;
        }
        if (ans >= 0) {
            const SubtitleEntry &e = m_model->entryAt(ans);
            if (posMs >= e.startMs && posMs < e.endMs) return ans;
        }
        return -1;
    }
    // Unsorted fallback (custom row orders): plain linear scan, same as before.
    for (int i = 0; i < n; ++i) {
        const SubtitleEntry &e = m_model->entryAt(i);
        if (posMs >= e.startMs && posMs < e.endMs) return i;
    }
    return -1;
}

const VideoPreview::BlockLayout &VideoPreview::cachedBlockLayout() const {
    const QRect curVideo = fittedVideoRect();
    const qint64 posMs = m_player ? m_player->position() : 0;
    const int idx = subtitleIndexAt(posMs);
    const qint64 curKey = idx >= 0 ? m_model->entryAt(idx).startMs : -1;
    if (!m_layoutDirty && m_lastVideoRect == curVideo && m_lastLayoutKey == curKey && m_lastSelectedRow == m_selectedRow)
        return m_cachedLayout;
    m_cachedLayout = subtitleBlockLayout();
    m_lastVideoRect = curVideo; m_lastLayoutKey = curKey; m_lastSelectedRow = m_selectedRow; m_layoutDirty = false;
    return m_cachedLayout;
}

VideoPreview::BlockLayout VideoPreview::subtitleBlockLayout() const {
    BlockLayout bl;
    const QRectF video = fittedVideoRect();
    if (video.isEmpty()) return bl;
    const SubtitleStyle defaultFallback;
    const SubtitleStyle &styleRef = m_hasSubtitleStyle ? m_subtitleStyle : defaultFallback;
    const SubtitleEntry *entry = nullptr;
    const qint64 posMs = m_player->position();
    if (m_model) {
        const int idx = subtitleIndexAt(posMs);
        if (idx >= 0) entry = &m_model->entryAt(idx);
        else if (m_selectedRow >= 0 && m_selectedRow < m_model->rowCount()) entry = &m_model->entryAt(m_selectedRow);
    }
    if (entry) { bl.mainText = entry->text; bl.transText = entry->translation; }
    else { bl.mainText = tr("字幕預覽"); bl.transText.clear(); }
    const SubtitleStyle &s = styleRef;
    const double scale = video.height() / 1080.0;
    const bool hasTrans = wantsTranslationLine(s, entry) && !bl.transText.isEmpty();
    if (!hasTrans) bl.transText.clear(); bl.hasTranslation = hasTrans;
    const double mainH = mainLineH(s); const double transH = hasTrans ? transLineH(s) : 0.0;
    double mainCentre1080 = 0.0, transCentre1080 = 0.0;
    if (s.posY >= 0.0) { const double blockH = mainH + transH; const double centerY = qBound(0.02, s.posY, 0.98) * 1080.0; mainCentre1080 = centerY - blockH / 2.0 + mainH / 2.0; transCentre1080 = centerY + blockH / 2.0 - transH / 2.0; }
    else if (s.position == 1) { mainCentre1080 = s.marginV + mainH / 2.0; transCentre1080 = s.marginV + mainH + transH / 2.0 + 4.0; }
    else if (s.position == 2) { mainCentre1080 = 540.0 - transH / 2.0; transCentre1080 = 540.0 + mainH / 2.0; }
    else { mainCentre1080 = 1080.0 - s.marginV - mainH / 2.0; transCentre1080 = 1080.0 - (s.marginV + qMax(1, s.fontSize) + 4.0) - transH / 2.0; }
    const double centreXNorm = (s.posY >= 0.0 ? qBound(0.02, s.posX, 0.98) : 0.5);
    const double centrePxX = video.left() + centreXNorm * video.width();
    bl.mainCentre = QPointF(centrePxX, video.top() + mainCentre1080 * scale);
    bl.transCentre = QPointF(centrePxX, video.top() + transCentre1080 * scale);
    QFont f(s.fontFamily.isEmpty() ? QStringLiteral("Arial") : s.fontFamily);
    f.setPixelSize(qMax(6, int(s.fontSize * scale))); f.setBold(s.bold); f.setItalic(s.italic);
    QFontMetrics fm(f); qreal textW = fm.horizontalAdvance(bl.mainText); qreal lineH = fm.height();
    QRectF bounds(bl.mainCentre.x() - textW / 2.0 - 12, bl.mainCentre.y() - lineH / 2.0 - 5, textW + 24, lineH + 10);
    if (hasTrans) { QFont tf = f; tf.setPixelSize(qMax(6, int(s.bilingualFontSize * scale))); QFontMetrics tfm(tf); const qreal tw = tfm.horizontalAdvance(bl.transText); const qreal th = tfm.height(); bounds = bounds.united(QRectF(bl.transCentre.x() - tw / 2.0 - 12, bl.transCentre.y() - th / 2.0 - 5, tw + 24, th + 10)); }
    bl.bounds = bounds; bl.valid = true; return bl;
}

void VideoPreview::drawOutlinedText(QPainter &p, const QString &txt, const QColor &fg, const QPointF &centre, qreal fontPx, int outlinePx, const QColor &outlineColor, bool bgBox, const QColor &bgColor) const {
    if (txt.isEmpty()) return;
    QFont f = p.font(); f.setPixelSize(qMax(6, int(fontPx))); p.setFont(f);
    QFontMetrics fm(p.font()); const int textW = fm.horizontalAdvance(txt); const int lineH = fm.height();
    if (bgBox) { QRectF box(centre.x() - textW / 2.0 - 10, centre.y() - lineH / 2.0 - 3, textW + 20, lineH + 6); p.setPen(Qt::NoPen); p.setBrush(bgColor); p.drawRoundedRect(box, 3, 3); }
    QRectF target(centre.x() - textW / 2.0, centre.y() - lineH / 2.0, textW, lineH);
    if (outlinePx > 0) {
        QPainterPath path; QFontMetricsF fmF(p.font()); const qreal textWf = fmF.horizontalAdvance(txt); const qreal ascent = fmF.ascent(); const QPointF baseline(target.left() + (target.width() - textWf)/2.0, target.top() + (target.height() + ascent)/2.0 - 1); path.addText(baseline, p.font(), txt);
        const SubtitleStyle &ss = m_subtitleStyle;
        if (ss.shadowWidth > 0 && ss.shadowOpacity > 0) {
            QColor sc = ss.shadowColor.isValid() ? ss.shadowColor : QColor(0, 0, 0);
            sc.setAlpha(qBound(0, ss.shadowOpacity * 255 / 100, 255));
            p.setPen(Qt::NoPen); p.setBrush(sc);
            QPainterPath sp = path;
            sp.translate(ss.shadowWidth, ss.shadowWidth);
            p.drawPath(sp);
        }
        p.setPen(QPen(outlineColor, outlinePx * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); p.drawPath(path); p.setPen(Qt::NoPen); p.setBrush(fg); p.drawPath(path); p.setBrush(Qt::NoBrush);
    } else {
        const SubtitleStyle &ss = m_subtitleStyle;
        if (ss.shadowWidth > 0 && ss.shadowOpacity > 0) {
            QColor sc = ss.shadowColor.isValid() ? ss.shadowColor : QColor(0, 0, 0);
            sc.setAlpha(qBound(0, ss.shadowOpacity * 255 / 100, 255));
            p.setPen(sc);
            p.drawText(target.translated(ss.shadowWidth, ss.shadowWidth), Qt::AlignCenter, txt);
        }
        p.setPen(fg); p.drawText(target, Qt::AlignCenter, txt);
    }
}

QRectF VideoPreview::safeFrameSafeRect(const QRectF &area) const {
    if (m_safePreset == int(SafeFrameGeneral)) return QRectF(area.left() + area.width()*0.06, area.top() + area.height()*0.06, area.width()*0.88, area.height()*0.88);
    if (m_safePreset == int(SafeFrameYouTube)) return QRectF(area.left() + area.width()*0.07, area.top() + area.height()*0.07, area.width()*0.86, area.height()*0.69);
    if (m_safePreset == int(SafeFrameYouTubeShorts)) return QRectF(area.left() + area.width()*0.07, area.top() + area.height()*0.12, area.width()*0.80, area.height()*0.66);
    if (m_safePreset == int(SafeFrameFacebook)) return QRectF(area.left() + area.width()*0.06, area.top() + area.height()*0.06, area.width()*0.88, area.height()*0.76);
    if (m_safePreset == int(SafeFrameReels)) return QRectF(area.left() + area.width()*0.07, area.top() + area.height()*0.13, area.width()*0.79, area.height()*0.58);
    if (m_safePreset == int(SafeFrameTikTok)) return QRectF(area.left() + area.width()*0.06, area.top() + area.height()*0.13, area.width()*0.80, area.height()*0.64);
    if (m_safePreset == int(SafeFrameIGStory)) return QRectF(area.left() + area.width()*0.07, area.top() + area.height()*0.16, area.width()*0.86, area.height()*0.60);
    return QRectF();
}

void VideoPreview::paintSafeFrame(QPainter &painter, const QRectF &area) const {
    if (m_safePreset == 0 || area.width() < 10 || area.height() < 10) return;
    auto band = [&](const QRectF &zone, const QString &label, const QColor &fill) {
        if (zone.width() < 2 || zone.height() < 2) return;
        painter.fillRect(zone, fill); painter.setPen(QPen(fill.darker(120), 1, Qt::DashLine)); painter.drawRect(zone.adjusted(0.5, 0.5, -0.5, -0.5));
        if (area.width() > 200 && zone.height() > 18) { painter.setPen(QColor(255, 255, 255, 210)); QFont f = painter.font(); f.setPointSizeF(7.5); f.setBold(true); painter.setFont(f); painter.drawText(zone.adjusted(5, 2, -5, -2), Qt::AlignCenter, label); }
    };
    struct BandInfo { QRectF rect; QString label; };
    QVector<BandInfo> bands; const QRectF safeRect = safeFrameSafeRect(area);
    if (m_safePreset == int(SafeFrameYouTube)) bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.20, area.width(), area.height()*0.20), tr("YouTube · 標題/控制列")};
    else if (m_safePreset == int(SafeFrameYouTubeShorts)) { bands << BandInfo{QRectF(area.left(), area.top(), area.width(), area.height()*0.10), tr("Shorts · 頂部")}; bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.18, area.width(), area.height()*0.18), tr("Shorts · 文案/音樂")}; bands << BandInfo{QRectF(area.right() - area.width()*0.13, area.top(), area.width()*0.13, area.height()), tr("Shorts · 按鈕列")}; }
    else if (m_safePreset == int(SafeFrameFacebook)) { bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.15, area.width(), area.height()*0.15), tr("Facebook · 文案/按鈕")}; }
    else if (m_safePreset == int(SafeFrameReels)) { bands << BandInfo{QRectF(area.left(), area.top(), area.width(), area.height()*0.11), tr("Reels · 帳號/音訊")}; bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.26, area.width(), area.height()*0.26), tr("Reels · 文案/按鈕")}; bands << BandInfo{QRectF(area.right() - area.width()*0.14, area.top(), area.width()*0.14, area.height()), tr("Reels · 側邊按鈕")}; }
    else if (m_safePreset == int(SafeFrameTikTok)) { bands << BandInfo{QRectF(area.left(), area.top(), area.width(), area.height()*0.12), tr("TikTok · 帳號/說明")}; bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.18, area.width(), area.height()*0.18), tr("TikTok · 文案/音樂")}; bands << BandInfo{QRectF(area.right() - area.width()*0.14, area.top(), area.width()*0.14, area.height()), tr("TikTok · 按鈕列")}; }
    else if (m_safePreset == int(SafeFrameIGStory)) { bands << BandInfo{QRectF(area.left(), area.top(), area.width(), area.height()*0.14), tr("限動 · 帳號/時間")}; bands << BandInfo{QRectF(area.left(), area.bottom() - area.height()*0.20, area.width(), area.height()*0.20), tr("限動 · 回覆列")}; }
    for (const auto &b : bands) band(b.rect, b.label, QColor(255, 64, 64, 70));
    if (m_safePreset == int(SafeFrameGeneral)) { QPen pen(QColor(120, 220, 255, 170), 1, Qt::DashLine); painter.setPen(pen); painter.drawRect(QRectF(area.left() + area.width()*0.05, area.top() + area.height()*0.05, area.width()*0.90, area.height()*0.90)); painter.drawRect(QRectF(area.left() + area.width()*0.10, area.top() + area.height()*0.10, area.width()*0.80, area.height()*0.80)); }
    if (!safeRect.isEmpty()) { QPen greenPen(QColor(92, 255, 120, 220), 1.6, Qt::DashLine); greenPen.setDashPattern({6, 4}); painter.setPen(greenPen); painter.setBrush(QColor(92, 255, 120, 18)); painter.drawRoundedRect(safeRect.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6); const QString safeLabel = tr("字幕安全區"); QFont labelFont = painter.font(); labelFont.setPointSizeF(8); labelFont.setBold(true); painter.setFont(labelFont); QFontMetricsF fm(labelFont); const qreal pillW = fm.horizontalAdvance(safeLabel) + 18; const qreal pillH = fm.height() + 6; QRectF pill(safeRect.center().x() - pillW/2, safeRect.top() - pillH/2, pillW, pillH); painter.setPen(Qt::NoPen); painter.setBrush(QColor(92, 255, 120, 235)); painter.drawRoundedRect(pill, pillH/2, pillH/2); painter.setPen(QColor(20, 40, 20)); painter.drawText(pill, Qt::AlignCenter, safeLabel); }
}

// ── Overlay rendering (cached) ────────────────────────────────────────────

// Paints safe-frame, subtitle block and drag guides in *widget* coordinates.
// Shared by the SW cached overlay image and the HW top-level overlay window.
void VideoPreview::paintOverlayContent(QPainter &p) const {
    const QRect videoRect = fittedVideoRect();
    if (videoRect.isEmpty()) return;
    paintSafeFrame(p, QRectF(videoRect));

    const BlockLayout &bl = cachedBlockLayout();
    if (bl.valid) {
        const SubtitleStyle &s = m_subtitleStyle;
        const double scale = videoRect.height() / 1080.0;
        drawOutlinedText(p, bl.mainText, s.textColor.isValid() ? s.textColor : QColor(Qt::white), bl.mainCentre, s.fontSize * scale, s.outlineWidth, s.outlineColor, s.showBg, s.showBg && s.bgColor.isValid() ? s.bgColor : QColor(0, 0, 0, 165));
        if (bl.hasTranslation) drawOutlinedText(p, bl.transText, s.bilingualColor.isValid() ? s.bilingualColor : QColor(255, 255, 180), bl.transCentre, s.bilingualFontSize * scale, s.outlineWidth, s.outlineColor, s.showBg, s.showBg && s.bgColor.isValid() ? s.bgColor : QColor(0, 0, 0, 165));
        if (m_cursorOverSubtitle || m_draggingSubtitle) {
            QPen pen(UiTheme::accent(), m_draggingSubtitle ? 1.8 : 1.1, Qt::DashLine);
            pen.setDashPattern({4, 3});
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(bl.bounds.adjusted(-4, -4, 4, 4), 6, 6);
        }
    }
    if (m_draggingSubtitle && (m_snapX || m_snapY)) {
        QPen guide(UiTheme::accent(), 1.4, Qt::DashLine); guide.setDashPattern({6, 4});
        p.setPen(guide); p.setBrush(Qt::NoBrush);
        if (m_snapX) { const qreal gx = videoRect.left() + m_snapGuideX * videoRect.width(); p.drawLine(QPointF(gx, videoRect.top()), QPointF(gx, videoRect.bottom())); }
        if (m_snapY) { const qreal gy = videoRect.top() + m_snapGuideY * videoRect.height(); p.drawLine(QPointF(videoRect.left(), gy), QPointF(videoRect.right(), gy)); }
    }
}

const QImage &VideoPreview::ensureOverlayImage(const QRect &videoRect) {
    const qreal dpr = devicePixelRatioF();
    if (!m_overlayDirty && !m_overlayImage.isNull()
        && m_overlayImageLogicalSize == videoRect.size()
        && qFuzzyCompare(m_overlayImageDpr + 1.0, dpr + 1.0)) {
        return m_overlayImage;
    }
    QImage img(videoRect.size() * dpr, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    // Content is expressed in widget coordinates; shift so the image origin
    // matches the video rect's top-left corner.
    p.translate(-videoRect.topLeft());
    paintOverlayContent(p);
    p.end();
    m_overlayImage = img;
    m_overlayImageLogicalSize = videoRect.size();
    m_overlayImageDpr = dpr;
    m_overlayDirty = false;
    return m_overlayImage;
}

void VideoPreview::renderHardwareOverlay(QPainter &p) {
    const QRect video = fittedVideoRect();
    if (video.isEmpty()) return;
    const QImage &overlay = ensureOverlayImage(video);
    p.drawImage(0, 0, overlay);
    paintPlaybackFlash(p, QRectF(0, 0, video.width(), video.height()));
    if (!m_currentMediaPath.isEmpty() && m_videoResolution.isValid()) {
        p.setRenderHint(QPainter::Antialiasing, false);
        QFont f = p.font(); f.setPointSizeF(7); p.setFont(f);
        QRect badgeRect(video.width() - 42, 4, 38, 14);
        p.setBrush(QColor(0, 0, 0, 90));
        p.setPen(QColor(255, 255, 255, 30));
        p.drawRoundedRect(badgeRect, 3, 3);
        p.setPen(QColor(255, 255, 255, 180));
        p.drawText(badgeRect, Qt::AlignCenter,
                   m_hardwarePreview ? QStringLiteral("GPU") : QStringLiteral("CPU"));
    }
}

// ── Scrubber cues & play flash ───────────────────────────────────────────

void VideoPreview::refreshCueTicks() {
    m_cueTicks = PlaybackCues::cueTickNorms(m_model, m_player ? m_player->duration() : 0);
    if (m_bar) m_bar->setCues(m_cueTicks);
}

void VideoPreview::startPlaybackFlash(bool nowPlaying) {
    if (!m_player || m_player->source().isEmpty()) return;
    // Show the state the next tap yields: pausing flashes Play, resuming
    // flashes Pause. Causality in one frame (icon + centre glyph together).
    m_flash = nowPlaying ? PlaybackFlash::Pause : PlaybackFlash::Play;
    m_flashStartMs = QDateTime::currentMSecsSinceEpoch();
    if (!m_flashTimer) {
        m_flashTimer = new QTimer(this);
        m_flashTimer->setInterval(16);
        connect(m_flashTimer, &QTimer::timeout, this, [this] {
            if (m_flash == PlaybackFlash::None) return;
            if (QDateTime::currentMSecsSinceEpoch() - m_flashStartMs > 420) {
                m_flashTimer->stop();
                m_flash = PlaybackFlash::None;
            }
            // Repaint only. The flash is drawn fresh on top of the cached
            // overlay every frame — do not dirty the subtitle cache here.
            if (m_topLevelOverlay && m_topLevelOverlay->isVisible())
                m_topLevelOverlay->update();
            else
                update();
        });
    }
    m_flashTimer->start();
}

// A translucent rounded chip at the video centre with the play/pause glyph,
// easing out over ~420 ms. Painted in widget coordinates (SW) or translated
// overlay coordinates (HW); never cached into the subtitle overlay image.
void VideoPreview::paintPlaybackFlash(QPainter &p, const QRectF &videoRect) const {
    if (m_flash == PlaybackFlash::None || videoRect.isEmpty()) return;
    const qreal t = qreal(QDateTime::currentMSecsSinceEpoch() - m_flashStartMs) / 420.0;
    if (t < 0.0 || t >= 1.0) return;
    const qreal a   = (1.0 - t) * (1.0 - t);      // ease-out fade
    const qreal pop = 1.0 + 0.18 * (1.0 - t);     // slight settle-down scale
    const QPointF c = videoRect.center();
    const qreal side = qMin(videoRect.width(), videoRect.height()) * 0.16 + 20.0;
    const qreal chipW = side * pop;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, int(140 * a)));
    p.drawRoundedRect(QRectF(c.x() - chipW / 2, c.y() - chipW / 2, chipW, chipW), 22, 22);
    p.translate(c.x() - 17 * pop, c.y() - 17 * pop);
    p.scale(34.0 * pop / 24.0, 34.0 * pop / 24.0);
    p.setPen(QPen(QColor(255, 255, 255, int(235 * a)), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    UiIcon::paintGlyph(p, m_flash == PlaybackFlash::Play ? UiIcon::Glyph::PlayFill
                                                         : UiIcon::Glyph::PauseFill);
    p.restore();
}

void VideoPreview::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), UiTheme::windowBg());
    const QRect display = displayRect();
    p.fillRect(display, UiTheme::panelHover());

    // Video renders via QVideoWidget (QRhi/D3D11) and subtitles via
    // TopLevelSubtitleOverlay for both CPU and GPU decode modes.
    if (m_player->source().isEmpty()) {
        p.setPen(UiTheme::textMuted());
        p.drawText(display, Qt::AlignCenter, tr("No video loaded"));
    } else if (!m_lastErrorText.isEmpty() && !m_hasReceivedFrame) {
        p.setPen(UiTheme::textMuted());
        p.drawText(display.adjusted(16, 16, -16, -16),
                   Qt::AlignCenter | Qt::TextWordWrap, m_lastErrorText);
    } else if (!m_videoWidget || !m_videoWidget->isVisible()) {
        p.setPen(UiTheme::textMuted());
        p.drawText(display, Qt::AlignCenter,
                   m_hardwarePreview ? tr("GPU 解碼中…") : tr("正在載入影片…"));
        if (m_hardwarePreview) {
            p.setPen(UiTheme::textSecond());
            QFont f = p.font(); f.setPointSizeF(8); p.setFont(f);
            p.drawText(display.adjusted(0, 20, 0, 20), Qt::AlignCenter, hardwareStatusText());
        }
    }
}

void VideoPreview::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    invalidateLayoutCache();
    m_overlayDirty = true;
    updateVideoWidgetGeometry();
    updateTopLevelOverlayGeometry();
    updateVolumeGeometry();
    if (m_hoverPopup && m_hoverPopup->isVisible()) updateHoverPopupGeometry(m_hoverNorm);
    update();
    requestOverlayUpdate(true);
}
void VideoPreview::moveEvent(QMoveEvent *e) {
    QWidget::moveEvent(e);
    updateTopLevelOverlayGeometry();
    updateVolumeGeometry();
    if (m_hoverPopup && m_hoverPopup->isVisible()) updateHoverPopupGeometry(m_hoverNorm);
}
void VideoPreview::showEvent(QShowEvent *e) {
    QWidget::showEvent(e);
    if (window()) window()->installEventFilter(this);
    // Defer heavy overlay geometry to next event loop so QStackedWidget
    // page switch returns immediately.
    QTimer::singleShot(0, this, [this]{
        if (!isVisible()) return;
        updateVideoWidgetGeometry();
        updateTopLevelOverlayGeometry();
        updateVolumeGeometry();
        requestOverlayUpdate(true);
    });
}
void VideoPreview::hideEvent(QHideEvent *e) {
    QWidget::hideEvent(e);
    if (m_topLevelOverlay) m_topLevelOverlay->hide();
    if (m_volumePopup) m_volumePopup->hide();
    if (m_hoverPopup) m_hoverPopup->hide();
    if (window()) window()->removeEventFilter(this);
}

// ── Playback position & coalesced scrubbing ──────────────────────────────

void VideoPreview::beginScrub() {
    if (!m_player || m_player->duration() <= 0) return;
    m_seeking = true;
    m_wasPlayingBeforeScrub = (m_player->playbackState() == QMediaPlayer::PlayingState);
    if (m_wasPlayingBeforeScrub) {
        m_suppressPlaybackFlash = true;
        m_player->pause();
        m_suppressPlaybackFlash = false;
    }
    m_scrubCoalescer.begin();
}

void VideoPreview::scrubTo(qint64 posMs) {
    if (!m_player || m_player->duration() <= 0) return;
    const qint64 dur = m_player->duration();
    const qint64 pos = qBound<qint64>(0, posMs, dur);
    if (m_bar && !m_bar->isScrubbing()) {
        m_bar->setValue(qreal(pos) / qreal(dur));
    }
    updateTimeLabel(pos, dur);
    emit positionChanged(pos);

    const int idx = subtitleIndexAt(pos);
    const qint64 key = (idx >= 0 && m_model) ? m_model->entryAt(idx).startMs : -1;
    if (key != m_lastSubtitleKey) {
        m_lastSubtitleKey = key;
        invalidateLayoutCache();
        requestOverlayUpdate(true);
    }

    const qint64 now = m_scrubClock.elapsed();
    if (auto target = m_scrubCoalescer.request(pos, now)) {
        dispatchSeek(*target);
    }
    armSeekTimer();
}

void VideoPreview::endScrub(qint64 posMs) {
    if (m_seekTimer) m_seekTimer->stop();
    m_seeking = false;
    if (m_player && m_player->duration() > 0) {
        const qint64 dur = m_player->duration();
        const qint64 pos = qBound<qint64>(0, posMs, dur);
        if (auto finalTarget = m_scrubCoalescer.end(pos)) {
            dispatchSeek(*finalTarget);
        }
        if (m_bar) m_bar->setValue(qreal(pos) / qreal(dur));
        updateTimeLabel(pos, dur);
        emit positionChanged(pos);
        const int idx = subtitleIndexAt(pos);
        const qint64 key = (idx >= 0 && m_model) ? m_model->entryAt(idx).startMs : -1;
        if (key != m_lastSubtitleKey) {
            m_lastSubtitleKey = key;
            invalidateLayoutCache();
            requestOverlayUpdate(true);
        }
    } else {
        m_scrubCoalescer.reset();
    }
    if (m_wasPlayingBeforeScrub) {
        m_wasPlayingBeforeScrub = false;
        m_suppressPlaybackFlash = true;
        if (m_player) m_player->play();
        m_suppressPlaybackFlash = false;
    }
}

void VideoPreview::applyPosition(qint64 posMs) {
    if (m_player->duration() <= 0) {
        // Media not ready yet (e.g. rebuild after HW/SW switch). Remember the
        // target; metaDataChanged/LoadedMedia applies it once ready.
        m_pendingSeekMs = qMax<qint64>(0, posMs);
        return;
    }
    const qint64 dur = m_player->duration();
    const qint64 pos = qBound<qint64>(0, posMs, dur);
    m_pendingSeekMs = -1;
    if (m_seekTimer) m_seekTimer->stop();
    m_scrubCoalescer.reset(pos);
    m_player->setPosition(pos);
    if (!m_seeking) m_bar->setValue(qreal(pos) / qreal(dur));
    updateTimeLabel(pos, dur);
    emit positionChanged(pos);

    const int idx = subtitleIndexAt(pos);
    const qint64 key = (idx >= 0 && m_model) ? m_model->entryAt(idx).startMs : -1;
    if (key != m_lastSubtitleKey) {
        m_lastSubtitleKey = key;
        invalidateLayoutCache();
        requestOverlayUpdate(true);
    }
}

void VideoPreview::seekTo(qint64 posMs) { applyPosition(posMs); }

void VideoPreview::togglePlayPause() { onPlayPause(); }

void VideoPreview::retranslateUi()
{
    if (m_playBtn) { m_playBtn->setToolTip(tr("播放 / 暫停 (Space)")); m_playBtn->setAccessibleName(tr("播放 / 暫停 (Space)")); }
    if (m_muteBtn) { m_muteBtn->setToolTip(tr("靜音 / 取消靜音")); m_muteBtn->setAccessibleName(tr("靜音 / 取消靜音")); }
    if (m_volumeSlider) m_volumeSlider->setToolTip(tr("音量"));
}

void VideoPreview::onPlayPause() {
    if (m_player->playbackState() == QMediaPlayer::PlayingState) m_player->pause();
    else m_player->play();
}

void VideoPreview::onScrubMoved(qreal norm) {
    if (m_player->duration() <= 0) return;
    seekToNorm(norm, false);
}

void VideoPreview::onScrubCommitted(qreal norm) {
    seekToNorm(norm, true);
}

void VideoPreview::onScrubHover(qreal norm, bool on) {
    if (on && m_player->duration() > 0) {
        m_hovering = true;
        m_hoverNorm = qBound(0.0, norm, 1.0);
        m_hoverPosMs = qint64(m_hoverNorm * m_player->duration());
        m_hoverLabel->setText(TimeFmt::formatClock(m_hoverPosMs, true));
        updateHoverPopupGeometry(m_hoverNorm);
        if (m_hoverPopup) {
            m_hoverPopup->show();
            m_hoverPopup->raise();
        }
    } else if (!m_bar->isScrubbing()) {
        m_hovering = false;
        if (m_hoverPopup) m_hoverPopup->hide();
    }
}

void VideoPreview::onPositionChanged(qint64 pos) {
    if (m_seeking || m_scrubCoalescer.isActive()) return;

    const int idx = subtitleIndexAt(pos);
    const qint64 key = (idx >= 0 && m_model) ? m_model->entryAt(idx).startMs : -1;
    const bool keyChanged = (key != m_lastSubtitleKey);

    // Playback ticks arrive at the source frame rate; forward them all.
    // Subtitle lookup is O(log n), so per-tick cost stays low.
    if (m_player->duration() > 0) {
        m_bar->setValue(qreal(pos) / qreal(m_player->duration()));
    }
    updateTimeLabel(pos, m_player->duration());
    emit positionChanged(pos);

    if (keyChanged) {
        m_lastSubtitleKey = key;
        invalidateLayoutCache();
        requestOverlayUpdate(true);
    }
}

void VideoPreview::onDurationChanged(qint64 dur) {
    // Duration arriving (or switching media) is the cue ticks' ruler —
    // rebuild once; entriesChanged covers the other input.
    m_lastTimeLabelDurSec = -1;
    refreshCueTicks();
    emit durationChanged(dur);
}

void VideoPreview::onPlayerStateChanged(QMediaPlayer::PlaybackState state) {
    const bool playing = state == QMediaPlayer::PlayingState;
    if (m_playBtn) {
        m_playBtn->setIcon(UiIcon::glyph(playing ? UiIcon::Glyph::PauseFill
                                                 : UiIcon::Glyph::PlayFill,
                                         UiTheme::text()));
    }
    // Centre-of-video tap confirmation, one frame with the icon swap.
    if (!m_suppressPlaybackFlash) startPlaybackFlash(playing);
}

void VideoPreview::updateMuteButtonIcon() {
    if (!m_muteBtn) return;
    // Volume level flows straight into the glyph — the cause is always visible.
    const UiIcon::Glyph g = (m_muted || m_volume <= 0.01f) ? UiIcon::Glyph::VolumeMuted
                          : (m_volume < 0.5f ? UiIcon::Glyph::VolumeLow
                                             : UiIcon::Glyph::VolumeHigh);
    m_muteBtn->setIcon(UiIcon::glyph(g, UiTheme::text()));
    if (m_volumeReadout)
        m_volumeReadout->setText(QStringLiteral("%1%").arg(qRound((m_muted ? 0.0f : m_volume) * 100.0f)));
}

void VideoPreview::onVolumeSliderChanged(int value) {
    const float v = qBound(0, value, 100) / 100.0f;
    m_volume = v;
    if (!m_muted) m_audio->setVolume(v);
    if (m_muted && v > 0.0f) {
        m_muted = false;
        m_audio->setMuted(false);
        m_audio->setVolume(v);
    }
    // Keep the level glyph + % readout in step with every change.
    updateMuteButtonIcon();
    AppConfig::instance().preview.volume = v;
    AppConfig::instance().preview.muted = m_muted;
    AppConfig::instance().save();
}

void VideoPreview::onMuteToggled() {
    m_muted = !m_muted;
    m_audio->setMuted(m_muted);
    if (m_volumeSlider) {
        m_volumeSlider->blockSignals(true);
        if (m_muted) {
            m_audio->setVolume(0.0f);
            m_volumeSlider->setValue(0);
        } else {
            m_audio->setVolume(m_volume);
            m_volumeSlider->setValue(qRound(m_volume * 100));
        }
        m_volumeSlider->blockSignals(false);
    } else {
        if (m_muted) m_audio->setVolume(0.0f);
        else m_audio->setVolume(m_volume);
    }
    updateMuteButtonIcon();
    AppConfig::instance().preview.muted = m_muted;
    AppConfig::instance().save();
    // Let the user see the effect: pop the strip briefly (it auto-hides).
    showVolumeSlider();
    scheduleVolumeHide();
}

void VideoPreview::setVolume(float volume) {
    volume = qBound(0.0f, volume, 1.0f);
    m_volume = volume;
    if (m_volumeSlider) {
        const int v = qRound(volume * 100);
        if (m_volumeSlider->value() != v) m_volumeSlider->setValue(v);
    }
    if (!m_muted && m_audio) m_audio->setVolume(volume);
    AppConfig::instance().preview.volume = volume;
    AppConfig::instance().save();
}

void VideoPreview::setMuted(bool muted) {
    if (m_muted == muted) return;
    m_muted = muted;
    if (m_audio) {
        m_audio->setMuted(muted);
        m_audio->setVolume(muted ? 0.0f : m_volume);
    }
    updateMuteButtonIcon();
    AppConfig::instance().preview.muted = muted;
    AppConfig::instance().save();
}

void VideoPreview::onPlayerErrorOccurred(QMediaPlayer::Error error, const QString &errorString) {
    Q_UNUSED(error)
    if (errorString.isEmpty()) return;
    if (m_hardwarePreview && !m_hardwareErrorNotified) {
        const QString lower = errorString.toLower();
        bool isHwIssue = lower.contains("hardware") || lower.contains("d3d11") || lower.contains("dxva") || lower.contains("cuda") || lower.contains("hwaccel") || lower.contains("codec");
        if (isHwIssue || !m_hasReceivedFrame) {
            m_hardwareErrorNotified = true;
            qWarning() << "[VideoPreview] hardware decode error:" << errorString << " -> fallback to SW";
            emit hardwareDecodeFailed(errorString);
            m_hardwarePreview = false;
            AppConfig::instance().preview.hardwarePreview = false;
            AppConfig::instance().save();
            applyHardwareDecodePreference();
            reloadCurrentMedia(true);
            applyHardwareMode();
            return;
        }
    }
    m_lastErrorText = errorString;
    update();
}

void VideoPreview::onPlayerMediaStatusChanged(QMediaPlayer::MediaStatus status) {
    if (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia) {
        if (m_pendingSeekMs >= 0 && m_player->duration() > 0) {
            qint64 target = qBound<qint64>(0, m_pendingSeekMs, m_player->duration());
            m_player->setPosition(target); m_pendingSeekMs = -1;
            if (m_pendingAutoPlay) { m_player->play(); m_pendingAutoPlay = false; }
        }
    }
}

void VideoPreview::keyPressEvent(QKeyEvent *e) { if (e->key() == Qt::Key_Space) { onPlayPause(); e->accept(); return; } QWidget::keyPressEvent(e); }
void VideoPreview::enterEvent(QEnterEvent *e) { m_hovering = true; QWidget::enterEvent(e); }
void VideoPreview::leaveEvent(QEvent *e) { m_hovering = false; m_cursorOverSubtitle = false; m_overlayDirty = true; scheduleVolumeHide(); unsetCursor(); update(); requestOverlayUpdate(true); QWidget::leaveEvent(e); }

void VideoPreview::mousePressEvent(QMouseEvent *e) {
    handleVideoMousePress(e, e->position());
    if (!e->isAccepted()) QWidget::mousePressEvent(e);
}

void VideoPreview::handleVideoMousePress(QMouseEvent *e, const QPointF &localPos) {
    if (e->button() == Qt::LeftButton) {
        const BlockLayout bl = cachedBlockLayout();
        if (bl.valid && bl.bounds.adjusted(-10, -10, 10, 10).contains(localPos)) {
            const QRectF video = fittedVideoRect();
            if (video.width() > 1 && video.height() > 1) {
                m_draggingSubtitle = true;
                const QPointF centre = bl.centre();
                const QPointF cursorNorm((localPos.x() - video.left()) / video.width(), (localPos.y() - video.top()) / video.height());
                const QPointF centreNorm((centre.x() - video.left()) / video.width(), (centre.y() - video.top()) / video.height());
                m_dragGrabNorm = centreNorm - cursorNorm;
                if (m_subtitleStyle.posY < 0.0) {
                    m_subtitleStyle.posX = qBound(0.02, centreNorm.x(), 0.98);
                    m_subtitleStyle.posY = qBound(0.02, centreNorm.y(), 0.98);
                    if (m_model) { m_model->style().posX = m_subtitleStyle.posX; m_model->style().posY = m_subtitleStyle.posY; }
                }
                setCursor(Qt::ClosedHandCursor); m_overlayDirty = true; requestOverlayUpdate(true); e->accept(); return;
            }
        }
        // Tap-to-toggle: the most direct gesture in a player. Commit on
        // release-without-drag; a short press history lets a double-click
        // revert cleanly in mouseDoubleClickEvent.
        if (displayRect().contains(localPos.toPoint())) {
            m_videoTapPending = true;
            m_videoTapStart = localPos;
            e->accept();
            return;
        }
    }
}

void VideoPreview::mouseMoveEvent(QMouseEvent *e) {
    handleVideoMouseMove(e, e->position());
    if (!e->isAccepted()) QWidget::mouseMoveEvent(e);
}

void VideoPreview::handleVideoMouseMove(QMouseEvent *e, const QPointF &localPos) {
    if (m_draggingSubtitle) {
        const QRectF video = fittedVideoRect();
        if (video.width() > 1 && video.height() > 1) {
            const QPointF cursorNorm(qBound(0.0, (localPos.x() - video.left()) / video.width(), 1.0), qBound(0.0, (localPos.y() - video.top()) / video.height(), 1.0));
            qreal nx = cursorNorm.x() + m_dragGrabNorm.x(); qreal ny = cursorNorm.y() + m_dragGrabNorm.y();
            applySnap(nx, ny);
            m_subtitleStyle.posX = qBound(0.02, nx, 0.98); m_subtitleStyle.posY = qBound(0.02, ny, 0.98);
            if (m_model) { m_model->style().posX = m_subtitleStyle.posX; m_model->style().posY = m_subtitleStyle.posY; }
            invalidateLayoutCache(); m_overlayDirty = true; requestOverlayUpdate(true); e->accept(); return;
        }
    }
    const BlockLayout bl = cachedBlockLayout();
    const bool over = bl.valid && bl.bounds.adjusted(-6, -6, 6, 6).contains(localPos);
    if (over != m_cursorOverSubtitle) { m_cursorOverSubtitle = over; setCursor(over ? Qt::OpenHandCursor : Qt::ArrowCursor); m_overlayDirty = true; requestOverlayUpdate(true); }
    // Dragged away from a pending tap: cancel, don't toggle (drag-away means
    // "no" — the pointer must be free to bail at any instant).
    if (m_videoTapPending && (localPos - m_videoTapStart).manhattanLength() > 6)
        m_videoTapPending = false;
}

void VideoPreview::mouseReleaseEvent(QMouseEvent *e) {
    handleVideoMouseRelease(e, e->position());
    if (!e->isAccepted()) QWidget::mouseReleaseEvent(e);
}

void VideoPreview::handleVideoMouseRelease(QMouseEvent *e, const QPointF &localPos) {
    if (m_draggingSubtitle && e->button() == Qt::LeftButton) {
        m_draggingSubtitle = false; m_snapX = false; m_snapY = false;
        m_lastDragEndMs = QDateTime::currentMSecsSinceEpoch();
        setCursor(m_cursorOverSubtitle ? Qt::OpenHandCursor : Qt::ArrowCursor);
        m_overlayDirty = true;
        emit subtitlePositionEdited(); e->accept(); requestOverlayUpdate(true); return;
    }
    if (m_videoTapPending && e->button() == Qt::LeftButton) {
        m_videoTapPending = false;
        if ((localPos - m_videoTapStart).manhattanLength() <= 6
            && displayRect().contains(localPos.toPoint())) {
            m_lastVideoToggleMs = QDateTime::currentMSecsSinceEpoch();
            onPlayPause();          // icon + centre flash confirm in the same frame
        }
        e->accept();
        return;
    }
}

void VideoPreview::mouseDoubleClickEvent(QMouseEvent *e) {
    handleVideoDoubleClick(e, e->position());
}

void VideoPreview::handleVideoDoubleClick(QMouseEvent *e, const QPointF &localPos) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastDragEndMs < 600) { e->accept(); return; }
    const BlockLayout bl = cachedBlockLayout();
    if (bl.valid && bl.bounds.adjusted(-6, -6, 6, 6).contains(localPos)) {
        m_subtitleStyle.posX = 0.5; m_subtitleStyle.posY = -1.0;
        if (m_model) { m_model->style().posX = 0.5; m_model->style().posY = -1.0; }
        invalidateLayoutCache(); m_overlayDirty = true; emit subtitlePositionEdited(); requestOverlayUpdate(true); e->accept(); return;
    }
    // A double-click arrives after the first tap already toggled. Mute the
    // second tap and revert the first — two instant state swaps, net zero,
    // no artificial 250 ms delay charged to every plain click.
    if (m_lastVideoToggleMs > 0 && now - m_lastVideoToggleMs < 450) {
        m_videoTapPending = false;
        m_lastVideoToggleMs = 0;
        onPlayPause();
    }
    e->accept();
}

void VideoPreview::wheelEvent(QWheelEvent *e) {
    // ±10% per notch over the bar (hit zone padded vertically a little).
    if (m_bar->geometry().adjusted(0, -8, 0, 8).contains(e->position().toPoint())) {
        if (m_player->duration() <= 0) { e->accept(); return; }
        int delta = e->angleDelta().y(); int step = (delta > 0) ? 100 : -100;
        const qint64 pos = m_player->position();
        applyPosition(pos + step * m_player->duration() / 1000); e->accept(); return;
    }
    QWidget::wheelEvent(e);
}

// (updateHoverTime superseded by the ScrubberBar hover hooks → onScrubHover.)
