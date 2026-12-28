// Coordinates asynchronous OCR, QR/barcode decoding, structured table/document/
// formula recognition, and translation workflows independently of Application.
#pragma once

#include "ocr/OcrEngine.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <functional>

namespace pinpix {

class Settings;

struct RecognitionHost {
  Settings*             settings = nullptr;
  QString               ocrLangs;
  QString               formulaEngine;
  QString               formulaModelDir;
  std::function<bool()> isOneShot;
};

class RecognitionCoordinator : public QObject {
  Q_OBJECT

public:
  explicit RecognitionCoordinator(RecognitionHost host,
                                  QObject*        parent = nullptr);

  void copyOcr(const QImage& image);
  void startQr(const QImage& image);
  void startOcr(const QImage& image, bool interactive);
  void openTableOcr(const QImage& image);
  void openDocumentOcr(const QImage& image);
  void openFormulaOcr(const QImage& image);
  void openTranslator(const QString&             text,
                      const QImage&              image = {},
                      const QVector<OcrTextBox>& boxes = {});
  int  runOcrCli(const QString& path) const;
  int  runFormulaCli(const QString& path) const;

signals:
  void pinClipboardRequested();
  void pinImageRequested(const QImage& image);
  void saveImageRequested(const QImage& image);
  void notificationRequested(const QString& message);
  void errorOccurred(const QString& message);

private:
  RecognitionHost   m_host;
  QPointer<QObject> m_copyOcrJob;
};

}  // namespace pinpix
