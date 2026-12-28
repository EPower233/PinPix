#include "util/OoxmlWriter.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>
#include "i18n/I18n.h"

#include <cmath>

#ifdef PINPIX_HAVE_ZLIB
#include <zlib.h>
#endif

namespace pinpix {
namespace {

QString xmlEscape(const QString& s) {
  QString out;
  out.reserve(s.size() + 16);
  for (QChar c : s) {
    switch (c.unicode()) {
      case '&':
        out += QStringLiteral("&amp;");
        break;
      case '<':
        out += QStringLiteral("&lt;");
        break;
      case '>':
        out += QStringLiteral("&gt;");
        break;
      case '"':
        out += QStringLiteral("&quot;");
        break;
      case '\'':
        out += QStringLiteral("&apos;");
        break;
      default:
        if (c.unicode() >= 0x20 || c == u'\n' || c == u'\t') { out += c; }
        break;
    }
  }
  return out;
}

QString excelColName(int col) {
  QString out;
  int     n = col + 1;
  while (n > 0) {
    const int rem = (n - 1) % 26;
    out.prepend(QChar('A' + rem));
    n = (n - 1) / 26;
  }
  return out;
}

quint32 computeCrc32(const QByteArray& data) {
#ifdef PINPIX_HAVE_ZLIB
  return quint32(::crc32(0L,
                         reinterpret_cast<const Bytef*>(data.constData()),
                         uInt(data.size())));
#else
  quint32 crc = 0xFFFFFFFFu;
  for (unsigned char b : data) {
    crc ^= b;
    for (int i = 0; i < 8; ++i) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
#endif
}

bool rawDeflate(const QByteArray& input, QByteArray* output) {
#ifdef PINPIX_HAVE_ZLIB
  if (input.isEmpty()) {
    output->clear();
    return true;
  }
  z_stream zs{};
  if (deflateInit2(&zs,
                   Z_DEFAULT_COMPRESSION,
                   Z_DEFLATED,
                   -MAX_WBITS,
                   8,
                   Z_DEFAULT_STRATEGY)
      != Z_OK) {
    return false;
  }
  zs.next_in  = reinterpret_cast<Bytef*>(const_cast<char*>(input.constData()));
  zs.avail_in = uInt(input.size());
  QByteArray out(int(deflateBound(&zs, uLong(input.size()))) + 64,
                 Qt::Uninitialized);
  zs.next_out   = reinterpret_cast<Bytef*>(out.data());
  zs.avail_out  = uInt(out.size());
  const int ret = deflate(&zs, Z_FINISH);
  deflateEnd(&zs);
  if (ret != Z_STREAM_END) { return false; }
  out.resize(int(zs.total_out));
  *output = std::move(out);
  return true;
#else
  Q_UNUSED(input)
  Q_UNUSED(output)
  return false;
#endif
}

void appendU16(QByteArray& buf, quint16 v) {
  char b[2];
  qToLittleEndian(v, b);
  buf.append(b, 2);
}

void appendU32(QByteArray& buf, quint32 v) {
  char b[4];
  qToLittleEndian(v, b);
  buf.append(b, 4);
}

bool writeBytesAtomic(const QString&    path,
                      const QByteArray& bytes,
                      QString*          error) {
  const QFileInfo fi(path);
  if (!QDir().mkpath(fi.absolutePath())) {
    if (error) {
      *error = QStringLiteral("Failed to create target directory: %1")
                   .arg(fi.absolutePath());
    }
    return false;
  }
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()
      || !f.commit()) {
    if (error) {
      *error = QStringLiteral("Failed to write file: %1").arg(f.errorString());
    }
    return false;
  }
  return true;
}

}  // namespace

QString TableGrid::toCsv() const {
  QStringList lines;
  for (const QStringList& row : cells) {
    QStringList escaped;
    for (const QString& cell : row) {
      QString c = cell;
      if (c.contains(u',') || c.contains(u'"') || c.contains(u'\n')) {
        c.replace(u'"', QStringLiteral("\"\""));
        c = QStringLiteral("\"%1\"").arg(c);
      }
      escaped << c;
    }
    lines << escaped.join(u',');
  }
  return lines.join(u'\n');
}

QString TableGrid::toTsv() const {
  QStringList lines;
  for (const QStringList& row : cells) {
    QStringList clean;
    for (QString c : row) {
      clean << c.replace(u'\t', u' ').replace(u'\n', u' ');
    }
    lines << clean.join(u'\t');
  }
  return lines.join(u'\n');
}

QString TableGrid::toMarkdown() const {
  if (isEmpty()) { return {}; }
  QStringList lines;
  for (int r = 0; r < cells.size(); ++r) {
    QStringList row = cells.at(r);
    while (row.size() < cols) { row << QString(); }
    for (QString& c : row) {
      c.replace(u'|', QStringLiteral("\\|"))
          .replace(u'\n', QStringLiteral(" "));
    }
    lines << (QStringLiteral("| ") + row.join(QStringLiteral(" | "))
              + QStringLiteral(" |"));
    if (r == 0) {
      QStringList sep;
      for (int c = 0; c < cols; ++c) { sep << QStringLiteral("---"); }
      lines << (QStringLiteral("| ") + sep.join(QStringLiteral(" | "))
                + QStringLiteral(" |"));
    }
  }
  return lines.join(u'\n');
}

QString DocumentLayout::toMarkdown() const {
  QStringList parts;
  int         imgIdx = 0;
  for (const auto& b : blocks) {
    switch (b.kind) {
      case DocumentBlock::Kind::Heading:
        parts << QStringLiteral("%1 %2").arg(
            QString(qBound(1, b.level, 3), u'#'),
            b.text.trimmed());
        break;
      case DocumentBlock::Kind::Paragraph:
        if (!b.text.trimmed().isEmpty()) { parts << b.text.trimmed(); }
        break;
      case DocumentBlock::Kind::Table:
        if (!b.table.isEmpty()) { parts << b.table.toMarkdown(); }
        break;
      case DocumentBlock::Kind::Image:
        ++imgIdx;
        parts << i18n::tr("![Image %1](image_%1.png)").arg(imgIdx);
        break;
    }
  }
  return parts.join(QStringLiteral("\n\n"));
}

QByteArray OoxmlWriter::buildZip(const QVector<ZipEntry>& entries,
                                 QString*                 error) {
  if (error) { error->clear(); }
  QByteArray archive;
  QByteArray central;

  for (const auto& entry : entries) {
    const QByteArray name = entry.name.toUtf8();
    const quint32    crc  = computeCrc32(entry.data);
    QByteArray       payload;
    quint16          method = 0;  // STORE
    if (rawDeflate(entry.data, &payload)
        && payload.size() < entry.data.size()) {
      method = 8;  // DEFLATE
    } else {
      payload = entry.data;
    }
    const quint32 localOffset = quint32(archive.size());

    // Local File Header
    appendU32(archive, 0x04034b50u);
    appendU16(archive, 20);
    appendU16(archive, 0x0800);  // UTF-8
    appendU16(archive, method);
    appendU16(archive, 0);
    appendU16(archive, 0);
    appendU32(archive, crc);
    appendU32(archive, quint32(payload.size()));
    appendU32(archive, quint32(entry.data.size()));
    appendU16(archive, quint16(name.size()));
    appendU16(archive, 0);
    archive.append(name);
    archive.append(payload);

    // Central Directory Entry
    appendU32(central, 0x02014b50u);
    appendU16(central, 20);
    appendU16(central, 20);
    appendU16(central, 0x0800);
    appendU16(central, method);
    appendU16(central, 0);
    appendU16(central, 0);
    appendU32(central, crc);
    appendU32(central, quint32(payload.size()));
    appendU32(central, quint32(entry.data.size()));
    appendU16(central, quint16(name.size()));
    appendU16(central, 0);
    appendU16(central, 0);
    appendU16(central, 0);
    appendU16(central, 0);
    appendU32(central, 0);
    appendU32(central, localOffset);
    central.append(name);
  }

  const quint32 centralOffset = quint32(archive.size());
  archive.append(central);
  // End of Central Directory Record
  appendU32(archive, 0x06054b50u);
  appendU16(archive, 0);
  appendU16(archive, 0);
  appendU16(archive, quint16(entries.size()));
  appendU16(archive, quint16(entries.size()));
  appendU32(archive, quint32(central.size()));
  appendU32(archive, centralOffset);
  appendU16(archive, 0);
  return archive;
}

bool OoxmlWriter::writeXlsx(const QString&   path,
                            const TableGrid& grid,
                            QString*         error) {
  if (grid.isEmpty()) {
    if (error) { *error = i18n::tr("Table is empty; cannot export"); }
    return false;
  }
  QStringList shared;
  QString     sheetRows;
  for (int r = 0; r < grid.cells.size(); ++r) {
    sheetRows += QStringLiteral("<row r=\"%1\">").arg(r + 1);
    const QStringList& row = grid.cells.at(r);
    for (int c = 0; c < row.size(); ++c) {
      const QString val     = row.at(c);
      const QString ref     = excelColName(c) + QString::number(r + 1);
      const QString trimmed = val.trimmed();
      bool          isNum   = false;
      const double  numVal  = trimmed.toDouble(&isNum);
      // Keep leading-zero IDs (e.g., 001234), '+'-prefixed values, and integers
      // exceeding IEEE-754 53-bit precision
      // (|v| > 9007199254740991) as strings so spreadsheets do not strip zeros
      // or lose precision.
      if (isNum) {
        static const QRegularExpression leadingZeroIntRe(
            QStringLiteral(R"(^[+-]?0\d+$)"));
        static const QRegularExpression pureIntRe(
            QStringLiteral(R"(^[+-]?\d+$)"));
        if (!std::isfinite(numVal) || trimmed.startsWith(u'+')
            || leadingZeroIntRe.match(trimmed).hasMatch()) {
          isNum = false;
        } else if (pureIntRe.match(trimmed).hasMatch()) {
          bool             ok64              = false;
          const qint64     i64               = trimmed.toLongLong(&ok64);
          constexpr qint64 kMaxSafeDoubleInt = 9007199254740991LL;  // 2^53 - 1
          if (!ok64 || i64 > kMaxSafeDoubleInt || i64 < -kMaxSafeDoubleInt) {
            isNum = false;
          }
        }
      }
      if (isNum && !trimmed.isEmpty()) {
        sheetRows += QStringLiteral("<c r=\"%1\"><v>%2</v></c>")
                         .arg(ref, xmlEscape(trimmed));
      } else {
        const int idx = shared.size();
        shared.append(val);
        sheetRows += QStringLiteral("<c r=\"%1\" t=\"s\"><v>%2</v></c>")
                         .arg(ref)
                         .arg(idx);
      }
    }
    sheetRows += QStringLiteral("</row>");
  }

  QString sharedXml
      = QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<sst "
            "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/"
            "main\" count=\"%1\" uniqueCount=\"%1\">")
            .arg(shared.size());
  for (const QString& s : shared) {
    sharedXml += QStringLiteral("<si><t xml:space=\"preserve\">%1</t></si>")
                     .arg(xmlEscape(s));
  }
  sharedXml += QStringLiteral("</sst>");

  const QString sheetXml
      = QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<worksheet "
            "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/"
            "main\">"
            "<sheetData>%1</sheetData></worksheet>")
            .arg(sheetRows);

  const QVector<ZipEntry> entries{
      {QStringLiteral("[Content_Types].xml"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<Types "
           "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
           "content-types\">"
           "<Default Extension=\"rels\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-package.relationships+xml\"/>"
           "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
           "<Override PartName=\"/xl/workbook.xml\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
           "<Override PartName=\"/xl/worksheets/sheet1.xml\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
           "<Override PartName=\"/xl/sharedStrings.xml\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+"
           "xml\"/>"
           "</Types>")},
      {QStringLiteral("_rels/.rels"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<Relationships "
           "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
           "relationships\">"
           "<Relationship Id=\"rId1\" "
           "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
           "relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
           "</Relationships>")},
      {QStringLiteral("xl/workbook.xml"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<workbook "
           "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/"
           "main\" "
           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/"
           "relationships\">"
           "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" "
           "r:id=\"rId1\"/></sheets></workbook>")},
      {QStringLiteral("xl/_rels/workbook.xml.rels"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<Relationships "
           "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
           "relationships\">"
           "<Relationship Id=\"rId1\" "
           "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
           "relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
           "<Relationship Id=\"rId2\" "
           "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
           "relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
           "</Relationships>")},
      {QStringLiteral("xl/sharedStrings.xml"), sharedXml.toUtf8()},
      {QStringLiteral("xl/worksheets/sheet1.xml"), sheetXml.toUtf8()},
  };
  const QByteArray zip = buildZip(entries, error);
  return !zip.isEmpty() && writeBytesAtomic(path, zip, error);
}

bool OoxmlWriter::writeDocx(const QString&        path,
                            const DocumentLayout& doc,
                            QString*              error) {
  if (doc.isEmpty()) {
    if (error) { *error = i18n::tr("Document is empty; cannot export"); }
    return false;
  }

  QVector<ZipEntry> entries;
  QString           relsXml = QStringLiteral(
      "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
      "<Relationships "
      "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
      "relationships\">");
  QString bodyXml;
  int     imgCount = 0;

  for (const auto& b : doc.blocks) {
    if (b.kind == DocumentBlock::Kind::Heading) {
      const int sz = b.level == 1 ? 36 : (b.level == 2 ? 28 : 24);
      bodyXml += QStringLiteral(
                     "<w:p><w:pPr><w:pStyle w:val=\"Heading%1\"/></w:pPr>"
                     "<w:r><w:rPr><w:b/><w:sz w:val=\"%2\"/></w:rPr><w:t "
                     "xml:space=\"preserve\">%3</w:t></w:r></w:p>")
                     .arg(qBound(1, b.level, 3))
                     .arg(sz)
                     .arg(xmlEscape(b.text));
    } else if (b.kind == DocumentBlock::Kind::Paragraph) {
      bodyXml
          += QStringLiteral(
                 "<w:p><w:r><w:t xml:space=\"preserve\">%1</w:t></w:r></w:p>")
                 .arg(xmlEscape(b.text));
    } else if (b.kind == DocumentBlock::Kind::Table && !b.table.isEmpty()) {
      bodyXml += QStringLiteral(
          "<w:tbl><w:tblPr><w:tblBorders>"
          "<w:top w:val=\"single\" w:sz=\"4\" w:color=\"888888\"/>"
          "<w:left w:val=\"single\" w:sz=\"4\" w:color=\"888888\"/>"
          "<w:bottom w:val=\"single\" w:sz=\"4\" w:color=\"888888\"/>"
          "<w:right w:val=\"single\" w:sz=\"4\" w:color=\"888888\"/>"
          "<w:insideH w:val=\"single\" w:sz=\"4\" w:color=\"CCCCCC\"/>"
          "<w:insideV w:val=\"single\" w:sz=\"4\" w:color=\"CCCCCC\"/>"
          "</w:tblBorders></w:tblPr>");
      for (const auto& row : b.table.cells) {
        bodyXml += QStringLiteral("<w:tr>");
        for (const QString& cell : row) {
          bodyXml += QStringLiteral(
                         "<w:tc><w:p><w:r><w:t "
                         "xml:space=\"preserve\">%1</w:t></w:r></w:p></w:tc>")
                         .arg(xmlEscape(cell));
        }
        bodyXml += QStringLiteral("</w:tr>");
      }
      bodyXml += QStringLiteral("</w:tbl>");
    } else if (b.kind == DocumentBlock::Kind::Image && !b.image.isNull()) {
      ++imgCount;
      QByteArray png;
      QBuffer    buf(&png);
      buf.open(QIODevice::WriteOnly);
      if (!b.image.save(&buf, "PNG")) { continue; }
      const QString rId    = QStringLiteral("rIdImg%1").arg(imgCount);
      const QString target = QStringLiteral("media/image%1.png").arg(imgCount);
      entries.append({QStringLiteral("word/") + target, png});
      relsXml += QStringLiteral(
                     "<Relationship Id=\"%1\" "
                     "Type=\"http://schemas.openxmlformats.org/officeDocument/"
                     "2006/relationships/image\" Target=\"%2\"/>")
                     .arg(rId, target);
      const qint64 maxCx = 5400000;  // ~15cm
      qint64       cx    = qint64(b.image.width()) * 9525;
      qint64       cy    = qint64(b.image.height()) * 9525;
      if (cx > maxCx && cx > 0) {
        cy = cy * maxCx / cx;
        cx = maxCx;
      }
      bodyXml
          += QStringLiteral(
                 "<w:p><w:r><w:drawing><wp:inline "
                 "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/"
                 "wordprocessingDrawing\">"
                 "<wp:extent cx=\"%1\" cy=\"%2\"/>"
                 "<wp:docPr id=\"%3\" name=\"Picture %3\"/>"
                 "<a:graphic "
                 "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/"
                 "main\">"
                 "<a:graphicData "
                 "uri=\"http://schemas.openxmlformats.org/drawingml/2006/"
                 "picture\">"
                 "<pic:pic "
                 "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/"
                 "picture\">"
                 "<pic:nvPicPr><pic:cNvPr id=\"%3\" "
                 "name=\"image%3.png\"/><pic:cNvPicPr/></pic:nvPicPr>"
                 "<pic:blipFill><a:blip "
                 "r:embed=\"%4\"/><a:stretch><a:fillRect/></a:stretch></"
                 "pic:blipFill>"
                 "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%1\" "
                 "cy=\"%2\"/></a:xfrm>"
                 "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr>"
                 "</pic:pic></a:graphicData></a:graphic></wp:inline></"
                 "w:drawing></w:r></w:p>")
                 .arg(cx)
                 .arg(cy)
                 .arg(imgCount)
                 .arg(rId);
    }
  }
  relsXml += QStringLiteral("</Relationships>");

  const QString docXml
      = QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<w:document "
            "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/"
            "main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/"
            "relationships\">"
            "<w:body>%1<w:sectPr/></w:body></w:document>")
            .arg(bodyXml);

  entries.prepend({QStringLiteral("word/document.xml"), docXml.toUtf8()});
  entries.prepend(
      {QStringLiteral("word/_rels/document.xml.rels"), relsXml.toUtf8()});
  entries.prepend(
      {QStringLiteral("_rels/.rels"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<Relationships "
           "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
           "relationships\">"
           "<Relationship Id=\"rId1\" "
           "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
           "relationships/officeDocument\" Target=\"word/document.xml\"/>"
           "</Relationships>")});
  entries.prepend(
      {QStringLiteral("[Content_Types].xml"),
       QByteArrayLiteral(
           "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
           "<Types "
           "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
           "content-types\">"
           "<Default Extension=\"rels\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-package.relationships+xml\"/>"
           "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
           "<Default Extension=\"png\" ContentType=\"image/png\"/>"
           "<Override PartName=\"/word/document.xml\" "
           "ContentType=\"application/"
           "vnd.openxmlformats-officedocument.wordprocessingml.document.main+"
           "xml\"/>"
           "</Types>")});

  const QByteArray zip = buildZip(entries, error);
  return !zip.isEmpty() && writeBytesAtomic(path, zip, error);
}

}  // namespace pinpix
