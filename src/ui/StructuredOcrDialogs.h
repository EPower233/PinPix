// Structured OCR result dialogs: editable table, document layout, and formula
// editor.
#pragma once

#include "ocr/StructuredOcr.h"

#include <QDialog>
#include <QImage>
#include <QString>

class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;

namespace pinpix {

class FormulaModelDownloader;

class TableResultDialog : public QDialog {
  Q_OBJECT

public:
  explicit TableResultDialog(const TableGrid& grid, QWidget* parent = nullptr);
  TableGrid currentGrid() const;

private:
  QTableWidget* m_table = nullptr;
};

class DocumentResultDialog : public QDialog {
  Q_OBJECT

public:
  explicit DocumentResultDialog(const DocumentLayout& doc,
                                QWidget*              parent = nullptr);
  DocumentLayout currentDocument() const;

private:
  DocumentLayout  m_doc;
  QPlainTextEdit* m_editor = nullptr;
};

class FormulaResultDialog : public QDialog {
  Q_OBJECT

public:
  explicit FormulaResultDialog(const QString& latex, QWidget* parent = nullptr);
  FormulaResultDialog(const FormulaRecognitionResult&  result,
                      const QImage&                    sourceImage,
                      const FormulaRecognitionOptions& options = {},
                      QWidget*                         parent  = nullptr);
  QString currentLatex() const;

signals:
  void pinFormulaRequested(const QString& latex);

private:
  void initUi(const FormulaRecognitionResult&  result,
              const QImage&                    sourceImage,
              const FormulaRecognitionOptions& options);
  void updatePreview();
  void refreshEngineBanner(const FormulaRecognitionResult& result);
  void runReRecognize();

  QImage                    m_sourceImage;
  FormulaRecognitionOptions m_options;
  QLabel*                   m_engineLabel      = nullptr;
  QPushButton*              m_downloadModelBtn = nullptr;
  QPushButton*              m_reRecognizeBtn   = nullptr;
  QProgressBar*             m_downloadProgress = nullptr;
  FormulaModelDownloader*   m_downloader       = nullptr;
  QLabel*                   m_sourcePreview    = nullptr;
  QPlainTextEdit*           m_latexEdit        = nullptr;
  QLabel*                   m_preview          = nullptr;
};

}  // namespace pinpix
