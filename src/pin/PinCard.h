#pragma once

#include <QImage>
#include <QUrl>
#include <QWidget>
#include <memory>

namespace pinpix {

struct PinPayload;

/// Interprets supported layout tags only without loading external resources;
/// generates plain text for HTML-only clipboards.
QString pinHtmlText(const QString& html);

class PinCard final : public QWidget {
  Q_OBJECT

public:
  explicit PinCard(const PinPayload& payload, QWidget* parent = nullptr);
  ~PinCard() override;

  QSize  preferredSize() const;
  QImage renderCard() const;
  void   setTextSelectable(bool enabled);
  bool   textSelectable() const;
  void   setIgnoreFormatting(bool ignore);
  bool   ignoreFormatting() const;
  bool   isFileCard() const;
  bool   isFormulaCard() const;
  QUrl   currentFileUrl() const;
  void   openSelectedFile();
  void   openSelectedFolder();
  bool   handleKey(QKeyEvent* event);
  void   copy(bool plainOnly = false, bool forceHtml = false);

signals:
  void copyTextRequested(const QString& plain, const QString& safeHtml);
  void copyFilesRequested(const QList<QUrl>& files);
  void copyImageRequested(const QImage& image);
  void openFileRequested(const QUrl& url);
  void openFolderRequested(const QUrl& url);
  void dragStarted(QPoint global);
  void dragged(QPoint global);
  void dragFinished();
  void menuRequested(QPoint global);
  void wheelRequested(QPoint                global,
                      double                steps,
                      Qt::KeyboardModifiers modifiers);
  void contentChanged();

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent*) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  struct Impl;
  std::unique_ptr<Impl> d;
  void                  setPage(int page);
  void                  draw(QPainter& painter, bool interactive) const;
};

}  // namespace pinpix
