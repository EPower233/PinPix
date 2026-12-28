// Native ZIP / OOXML writer (uses system ZLIB::ZLIB, zero external tool
// dependencies) Used by table OCR Excel export (.xlsx, M23) and document OCR
// Word export (.docx, M24).
#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pinpix {

struct TableGrid {
  int                  rows = 0;
  int                  cols = 0;
  QVector<QStringList> cells;

  bool    isEmpty() const { return rows <= 0 || cols <= 0 || cells.isEmpty(); }
  QString toCsv() const;
  QString toTsv() const;
  QString toMarkdown() const;
};

struct DocumentBlock {
  enum class Kind { Heading, Paragraph, Table, Image };
  Kind      kind  = Kind::Paragraph;
  int       level = 1;  ///< Heading level 1..3
  QString   text;       ///< Heading / Paragraph text
  TableGrid table;      ///< Table content
  QImage    image;      ///< Embedded image content
};

struct DocumentLayout {
  QVector<DocumentBlock> blocks;

  bool    isEmpty() const { return blocks.isEmpty(); }
  QString toMarkdown() const;
};

class OoxmlWriter {
public:
  struct ZipEntry {
    QString    name;
    QByteArray data;
  };

  /// Build a standard PKZIP archive byte array (DEFLATE + CRC32)
  static QByteArray buildZip(const QVector<ZipEntry>& entries,
                             QString*                 error = nullptr);

  /// Export standard Excel OpenXML (.xlsx)
  static bool writeXlsx(const QString&   path,
                        const TableGrid& grid,
                        QString*         error = nullptr);

  /// Export standard Word OpenXML (.docx) supporting headings, paragraphs,
  /// tables, and embedded PNGs
  static bool writeDocx(const QString&        path,
                        const DocumentLayout& doc,
                        QString*              error = nullptr);
};

}  // namespace pinpix
