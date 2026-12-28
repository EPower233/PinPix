// Unified Save / Export dialog: handles delivery for both screenshots and
// recordings
//
// Rationale (2026-10-17 user requirement):
//  - Post-capture **result overlay was removed** (captures auto-copy to
//  clipboard with no popup);
//  - "Save As" and "Save Recording (export GIF/WebP/MP4/copy GIF)" used to live
//  in two separate places
//    (tray/overlay buttons) and are now consolidated into two pages of **one
//    window**;
//  - Ending a recording **automatically opens** this window on the "Recording"
//  page, where format is chosen
//    (the original "deferred export + format selection" flow, moved from an
//    overlay into a proper window).
#pragma once

#include "record/GifEncoder.h"

#include <QDialog>
#include <QImage>
#include <QSize>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QHideEvent;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;
class QTimer;

namespace pinpix {

class RecordingPreviewWidget;

struct ExportResizeOptions {
  enum class Mode { Original, Pixels, Percent };
  Mode mode       = Mode::Original;
  int  width      = 0;
  int  height     = 0;
  int  percent    = 100;
  bool keepAspect = true;
};

/// Scale exported image by pixels or percentage (S45).
QImage scaleImageForExport(const QImage&              source,
                           const ExportResizeOptions& options);

class SaveExportDialog : public QDialog {
  Q_OBJECT

public:
  enum class Page { Screenshot, Recording };

  explicit SaveExportDialog(QWidget* parent = nullptr);

  /// Screenshot page data (empty image = no screenshot available)
  void setScreenshot(const QImage& image, const QString& savedPath);
  /// Recording page data
  void setRecording(int            frames,
                    qint64         elapsedMs,
                    const QString& note,
                    bool           available);
  /// Post-recording editor metadata (for timeline scrub preview, spatial crop,
  /// and speed/quality export, M34–M38)
  void                   setRecordingMedia(const QString& intermediatePath,
                                           const QSize&   frameSize,
                                           qint64         durationMs,
                                           const QImage&  initialPreview = {});
  void                   setRecoverableCount(int count);
  void                   setCanRerecord(bool canRerecord);
  RecordingExportOptions recordingExportOptions() const;

  void showPage(Page page);

  QString             selectedFormat() const;
  int                 selectedQuality() const;
  ExportResizeOptions resizeOptions() const;
  QImage              preparedScreenshot() const;

signals:
  void copyScreenshotRequested();
  void saveScreenshotRequested();
  void saveScreenshotAsRequested();
  void exportConfiguredRequested(const QString& format,
                                 int            quality,
                                 const QImage&  scaledImage);
  void editScreenshotRequested();
  void exportGifRequested();
  void exportWebpRequested();
  void exportMp4Requested();
  void copyGifRequested();
  void copyMp4Requested();
  void rerecordRequested();
  void recoverRecordingRequested();
  void discardRecordingRequested();

protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

private:
  void applyAutoClick();
  void stopPreviewPlayback();
  void loadPreviewFrameAt(int ms);
  void syncPreviewCropFromSpins();

  QTabWidget*             m_tabs            = nullptr;
  QLabel*                 m_shotPreview     = nullptr;
  QLabel*                 m_shotInfo        = nullptr;
  RecordingPreviewWidget* m_recPreview      = nullptr;
  QLabel*                 m_recInfo         = nullptr;
  QPushButton*            m_recPlayBtn      = nullptr;
  QPushButton*            m_setTrimStartBtn = nullptr;
  QPushButton*            m_setTrimEndBtn   = nullptr;
  QTimer*                 m_recPlayTimer    = nullptr;
  QSlider*                m_recScrubSlider  = nullptr;
  QLabel*                 m_recTimeLabel    = nullptr;
  QDoubleSpinBox*         m_trimStartSpin   = nullptr;
  QDoubleSpinBox*         m_trimEndSpin     = nullptr;
  QCheckBox*              m_cropEnableBox   = nullptr;
  QSpinBox*               m_cropXSpin       = nullptr;
  QSpinBox*               m_cropYSpin       = nullptr;
  QSpinBox*               m_cropWSpin       = nullptr;
  QSpinBox*               m_cropHSpin       = nullptr;
  bool                    m_syncingCrop     = false;
  QComboBox*              m_speedCombo      = nullptr;
  QComboBox*              m_recQualityCombo = nullptr;
  QString                 m_recIntermediatePath;
  QSize                   m_recFrameSize;
  qint64                  m_recDurationMs        = 0;
  QPushButton*            m_shotCopy             = nullptr;
  QPushButton*            m_shotSave             = nullptr;
  QPushButton*            m_shotSaveAs           = nullptr;
  QPushButton*            m_shotExportConfigured = nullptr;
  QPushButton*            m_shotEdit             = nullptr;
  QComboBox*              m_formatCombo          = nullptr;
  QSpinBox*               m_qualitySpin          = nullptr;
  QComboBox*              m_resizeMode           = nullptr;
  QSpinBox*               m_widthSpin            = nullptr;
  QSpinBox*               m_heightSpin           = nullptr;
  QSpinBox*               m_percentSpin          = nullptr;
  QCheckBox*              m_keepAspectCheck      = nullptr;
  QImage                  m_sourceImage;
  bool                    m_syncingSize      = false;
  QPushButton*            m_gif              = nullptr;
  QPushButton*            m_webp             = nullptr;
  QPushButton*            m_mp4              = nullptr;
  QPushButton*            m_copyGif          = nullptr;
  QPushButton*            m_copyMp4          = nullptr;
  QPushButton*            m_rerecord         = nullptr;
  QPushButton*            m_recoverRecording = nullptr;
  QPushButton*            m_discardRecording = nullptr;
  bool                    m_autoClickDone    = false;
};

}  // namespace pinpix
