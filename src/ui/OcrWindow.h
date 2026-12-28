// OCR result panel with side-by-side image/text highlighting, text
// post-processing (paragraph merge, smart spacing, half-width punctuation,
// vertical reflow), in-window language switching, QR URL actions, and handoff
// to table/document/formula OCR and translation.
#pragma once

#include "ocr/OcrEngine.h"

#include <QImage>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace pinpix {

class OcrImageView;

class OcrWindow : public QWidget {
  Q_OBJECT

public:
  explicit OcrWindow(QWidget* parent = nullptr);

  void setSourceImage(const QImage&              image,
                      const QVector<OcrTextBox>& boxes = {});
  void setQrText(const QStringList& texts, const QString& message);
  void setResult(const OcrResult& result);
  /// Diagnostic/test accessors for the current text and status banner.
  QString text() const;
  QString statusText() const;
  void    copyAll();
  void    copySelection();

signals:
  void reOcrRequested(const QImage& image, const QStringList& languages);
  void tableOcrRequested(const QImage& image);
  void documentOcrRequested(const QImage& image);
  void formulaOcrRequested(const QImage& image);
  void translateRequested(const QString&             text,
                          const QImage&              image,
                          const QVector<OcrTextBox>& boxes);
  void closed();

protected:
  void keyPressEvent(QKeyEvent* event) override;
  void closeEvent(QCloseEvent* event) override;

private:
  void updateUrlButton();
  void rebuildBoxRanges();
  void onDocumentContentsChange(int position, int charsRemoved, int charsAdded);
  void highlightCurrentLineBox();

  OcrImageView*            m_imageView  = nullptr;
  QPlainTextEdit*          m_editor     = nullptr;
  QLabel*                  m_status     = nullptr;
  QComboBox*               m_langCombo  = nullptr;
  QPushButton*             m_openUrlBtn = nullptr;
  QImage                   m_sourceImage;
  QVector<OcrTextBox>      m_boxes;
  QVector<int>             m_boxLineIndices;
  QVector<QPair<int, int>> m_boxRanges;
  bool                     m_rebuildingRanges = false;
  QString                  m_firstUrl;
};

}  // namespace pinpix
