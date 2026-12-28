// Interactive text and in-place image translation dialog.
#pragma once

#include "ocr/Translator.h"

#include <QDialog>
#include <QImage>
#include <QString>
#include <QVector>

class QComboBox;
class QLabel;
class QPlainTextEdit;

namespace pinpix {

class TranslateWindow : public QDialog {
  Q_OBJECT

public:
  explicit TranslateWindow(const QString&             sourceText,
                           const QImage&              sourceImage = {},
                           const QVector<OcrTextBox>& boxes       = {},
                           QWidget*                   parent      = nullptr);

signals:
  void pinImageRequested(const QImage& image);
  void saveImageRequested(const QImage& image);

private:
  void runTranslation();

  Translator*         m_translator = nullptr;
  QImage              m_sourceImage;
  QVector<OcrTextBox> m_boxes;
  QImage              m_translatedImage;
  QComboBox*          m_engineCombo     = nullptr;
  QComboBox*          m_targetLangCombo = nullptr;
  QPlainTextEdit*     m_sourceEdit      = nullptr;
  QPlainTextEdit*     m_resultEdit      = nullptr;
  QLabel*             m_imagePreview    = nullptr;
  QLabel*             m_statusLabel     = nullptr;
};

}  // namespace pinpix
