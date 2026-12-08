#pragma once
#include <QWidget>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QVideoSink>
#include <QVideoFrame>
#include <QVideoWidget>
#include <QSlider>
#include <QPushButton>
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTime>
#include <QThread>
#include <QTimer>
#include <QEnterEvent>
#include <QElapsedTimer>
#include "subtitlemodel.h"
#include "scrubcoalescer.h"

class ScrubberBar;

// VideoPreview — unified QRhi/QVideoWidget player widget.
//
// Design notes:
//  * Preview always plays at the source resolution and frame rate.
//  * Both CPU and GPU decode modes render through QVideoWidget (QRhi/D3D11
//    YUV->RGB shaders) paired with a top-level translucent overlay window so DWM
//    composites subtitles cleanly above the video surface without any CPU
//    toImage() frame readback.
//  * The subtitle/safe-frame overlay is rasterised ONCE into a cached QImage
//    and only rebuilt when its content inputs change (subtitle text, style,
//    selection, drag state, preset, video rect).
//  * Subtitle lookup is O(log n) (binary search, with an O(n) sortedness
//    check once per entriesChanged) instead of a linear scan per paint /
//    position change.
//  * Scrubbing uses ScrubCoalescer to pace decoder seeks to incoming decoded
//    frames while keeping UI feedback (bar, timecode, subtitle, waveform) 1:1.
class VideoPreview : public QWidget {
    Q_OBJECT
public:
    enum SafeFrame {
        SafeFrameNone = 0,
        SafeFrameGeneral,
        SafeFrameYouTube,
        SafeFrameYouTubeShorts,
        SafeFrameFacebook,
        SafeFrameReels,
        SafeFrameTikTok,
        SafeFrameIGStory
    };

    explicit VideoPreview(QWidget *parent = nullptr);
    ~VideoPreview() override;
    void loadMedia(const QString &path);
    void setSafeFrame(int preset);
    void setSubtitleStyle(const SubtitleStyle &style);
    void setModel(SubtitleModel *model);
    void setSelectedRow(int row);
    void onThemeChanged();

    void setHardwarePreview(bool enabled);
    bool isHardwarePreview() const { return m_hardwarePreview; }
    void retranslateUi();
    QString hardwareDecoderName() const;
    QString hardwareStatusText() const;
    void renderHardwareOverlay(QPainter &p);

    void setVolume(float volume);
    float volume() const { return m_volume; }
    void setMuted(bool muted);

public slots:
    void seekTo(qint64 posMs);
    void togglePlayPause();
    void beginScrub();
    void scrubTo(qint64 posMs);
    void endScrub(qint64 posMs);

signals:
    void positionChanged(qint64 posMs);
    void durationChanged(qint64 durationMs);
    void subtitlePositionEdited();
    void hardwareDecodeFailed(const QString &reason);

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void enterEvent(QEnterEvent *e) override;
    void leaveEvent(QEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void moveEvent(QMoveEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private slots:
    void onPlayPause();
    void onScrubMoved(qreal norm);
    void onScrubCommitted(qreal norm);
    void onScrubHover(qreal norm, bool on);
    void onPositionChanged(qint64 pos);
    void onDurationChanged(qint64 dur);
    void onPlayerStateChanged(QMediaPlayer::PlaybackState state);
    void onPlayerErrorOccurred(QMediaPlayer::Error error, const QString &errorString);
    void onPlayerMediaStatusChanged(QMediaPlayer::MediaStatus status);
    void onVolumeSliderChanged(int value);
    void onMuteToggled();

private:
    // ── frame pipeline & scrub pacing ─────────────────────────────────────
    void onSinkFrame(const QVideoFrame &frame);
    void dispatchSeek(qint64 posMs);
    void armSeekTimer();
    void onSeekTimerTimeout();
    void updateTimeLabel(qint64 posMs, qint64 durMs);
    void installVideoSurfaceFilters();
    bool isVideoSurfaceObject(const QObject *obj) const;
    void handleVideoMousePress(QMouseEvent *e, const QPointF &localPos);
    void handleVideoMouseMove(QMouseEvent *e, const QPointF &localPos);
    void handleVideoMouseRelease(QMouseEvent *e, const QPointF &localPos);
    void handleVideoDoubleClick(QMouseEvent *e, const QPointF &localPos);

    // ── subtitle lookup ───────────────────────────────────────────────────
    int  subtitleIndexAt(qint64 posMs) const;   // -1 when none; binary search
    void noteEntriesChanged();                  // revalidate sortedness + caches

    // ── helpers ───────────────────────────────────────────────────────────
    void applyPosition(qint64 posMs);
    void refreshChrome();
    QRect displayRect() const;
    QRect fittedVideoRect() const;
    void updateVideoWidgetGeometry();
    void updateTopLevelOverlayGeometry();
    void applyHardwareMode();
    void applyHardwareDecodePreference();
    void reloadCurrentMedia(bool preservePosition);
    void recreatePlayer(bool preservePosition = true);
    void updateMuteButtonIcon();
    void updateVolumeGeometry();
    void updateHoverPopupGeometry(qreal norm);
    void showVolumeSlider();
    void scheduleVolumeHide();
    static QString hardwareEnvValue(bool enabled);
    void requestOverlayUpdate(bool force = false);
    void verifyHardwareDecode(const QVideoFrame &frame);

    bool applySnap(qreal &nx, qreal &ny);
    QRectF safeFrameSafeRect(const QRectF &area) const;
    void seekToNorm(qreal norm, bool commit);
    void handleMediaMeta();

    // ── scrubber cues & playback flash ────────────────────────────────────
    void refreshCueTicks();
    void startPlaybackFlash(bool nowPlaying);
    void paintPlaybackFlash(QPainter &p, const QRectF &videoRect) const;

    // ── overlay cache ─────────────────────────────────────────────────────
    struct BlockLayout {
        bool     valid = false;
        bool     hasTranslation = false;
        QString  mainText;
        QString  transText;
        QPointF  mainCentre;
        QPointF  transCentre;
        QRectF   bounds;
        QPointF  centre() const {
            return hasTranslation ? QPointF((mainCentre.x() + transCentre.x()) / 2.0,
                                            (mainCentre.y() + transCentre.y()) / 2.0)
                                  : mainCentre;
        }
    };
    BlockLayout subtitleBlockLayout() const;
    const BlockLayout &cachedBlockLayout() const;
    void invalidateLayoutCache();

    // Paints safe-frame + subtitle + drag guides in *widget* coordinates.
    // Shared by the SW cached image and the HW top-level overlay.
    void paintOverlayContent(QPainter &p) const;
    // Ensures m_overlayImage matches the current video rect / state.
    const QImage &ensureOverlayImage(const QRect &videoRect);

    void drawOutlinedText(QPainter &p, const QString &txt, const QColor &fg,
                          const QPointF &centre, qreal fontPx, int outlinePx,
                          const QColor &outlineColor, bool bgBox, const QColor &bgColor) const;
    void paintSafeFrame(QPainter &p, const QRectF &area) const;

    QMediaPlayer  *m_player  = nullptr;
    QAudioOutput  *m_audio   = nullptr;
    QVideoWidget  *m_videoWidget = nullptr;
    QWidget       *m_topLevelOverlay = nullptr; // top-level subtitle overlay above QVideoWidget
    ScrubCoalescer m_scrubCoalescer;
    QTimer        *m_seekTimer = nullptr;
    QElapsedTimer  m_scrubClock;
    bool           m_wasPlayingBeforeScrub = false;
    bool           m_suppressPlaybackFlash = false;
    bool           m_hasReceivedFrame = false;
    QString        m_lastErrorText;
    qint64         m_lastTimeLabelSec = -1;
    qint64         m_lastTimeLabelDurSec = -1;
    QSize          m_hoverPopupCachedSize;
    int            m_hoverPopupTextLen = -1;

    ScrubberBar   *m_bar = nullptr;          // custom-painted scrubber (see videopreview.cpp)
    QPushButton   *m_playBtn = nullptr;
    QLabel        *m_timeLabel = nullptr;
    // Floating timecode pill as a TOP-LEVEL window (same trick as
    // m_volumePopup / m_topLevelOverlay) so DWM composites it above
    // QVideoWidget's native D3D surface in GPU decode mode.
    QWidget       *m_hoverPopup = nullptr;
    QLabel        *m_hoverLabel = nullptr; // owned by m_hoverPopup
    QPushButton   *m_muteBtn = nullptr;
    // Floating volume strip as a TOP-LEVEL window (same trick as the HW
    // subtitle overlay): a child widget can never composite above the
    // QVideoWidget's native D3D surface on Windows, so stackUnder/raise
    // are futile in hardware-decode mode.
    QWidget       *m_volumePopup = nullptr;
    QSlider       *m_volumeSlider = nullptr; // owned by m_volumePopup
    QLabel        *m_volumeReadout = nullptr;// percent text, owned by m_volumePopup
    QTimer        *m_volumeHideTimer = nullptr;
    bool           m_volumeHovering = false;
    float          m_volume = 1.0f;
    bool           m_muted = false;
    bool           m_seeking  = false;
    bool           m_hovering  = false;
    qint64         m_hoverPosMs = 0;
    qreal          m_hoverNorm = 0.0;
    QSize          m_videoResolution;
    int            m_safePreset = 0;

    // Scrubber wayfinding: one normalized tick per subtitle start.
    QVector<qreal> m_cueTicks;

    // Brief centre-of-video glyph confirming the tap-to-toggle gesture.
    enum class PlaybackFlash { None, Play, Pause };
    PlaybackFlash  m_flash = PlaybackFlash::None;
    qint64         m_flashStartMs = 0;
    QTimer        *m_flashTimer = nullptr;

    // Tap-to-toggle play on the video area: commit on release-without-drag.
    bool           m_videoTapPending = false;
    QPointF        m_videoTapStart;
    qint64         m_lastVideoToggleMs = 0;

    SubtitleModel *m_model = nullptr;
    SubtitleStyle  m_subtitleStyle;
    bool           m_hasSubtitleStyle = true;
    int            m_selectedRow = -1;

    bool           m_hardwarePreview = false;
    bool           m_hardwareDecodeActive = false;

    QString        m_currentMediaPath;
    qint64         m_pendingSeekMs = -1;
    bool           m_pendingAutoPlay = false;
    bool           m_hardwareErrorNotified = false;
    qint64         m_lastSubtitleKey = -2;      // -2 = never computed

    // Entry sortedness cache; invalidated on entriesChanged.
    mutable int    m_entriesSorted = -1;        // -1 unknown, 0 unsorted, 1 sorted

    mutable BlockLayout m_cachedLayout;
    mutable bool        m_layoutDirty = true;
    mutable QRect       m_lastVideoRect;
    mutable qint64      m_lastLayoutKey = -3;
    mutable int         m_lastSelectedRow = -999;

    // Rasterised subtitle/safe-frame overlay, rebuilt only when inputs change.
    QImage         m_overlayImage;
    bool           m_overlayDirty = true;
    QSize          m_overlayImageLogicalSize;   // logical px of the cached image
    qreal          m_overlayImageDpr = 1.0;

    bool           m_draggingSubtitle = false;
    QPointF        m_dragGrabNorm;
    bool           m_cursorOverSubtitle = false;
    qint64         m_lastDragEndMs = 0;

    bool           m_snapX = false;
    bool           m_snapY = false;
    qreal          m_snapGuideX = 0.0;
    qreal          m_snapGuideY = 0.0;
};
