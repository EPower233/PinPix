#include "editor/EditorWindow.h"

#include "config/Settings.h"
#include "config/ShortcutMap.h"
#include "editor/ImagePrint.h"
#include "editor/LayerPanel.h"
#include "editor/ProjectFile.h"
#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Clipboard.h"

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QColorSpace>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMessageBox>
#include <QPageLayout>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextStream>
#include <QToolBar>
#include <QVBoxLayout>

namespace pinpix {

namespace {

QIcon toolIcon(ToolKind kind) {
  switch (kind) {
    case ToolKind::Select:
      return ui::iconToolSelect();
    case ToolKind::Arrow:
      return ui::iconToolArrow();
    case ToolKind::Rectangle:
      return ui::iconToolRectangle();
    case ToolKind::Ellipse:
      return ui::iconToolEllipse();
    case ToolKind::Pen:
      return ui::iconToolPen();
    case ToolKind::Text:
      return ui::iconToolText();
    case ToolKind::Highlight:
      return ui::iconToolHighlight();
    case ToolKind::Blur:
      return ui::iconToolBlur();
    case ToolKind::Mosaic:
      return ui::iconToolMosaic();
    case ToolKind::Number:
      return ui::iconToolNumber();
    case ToolKind::Polyline:
      return ui::iconToolPen();
    case ToolKind::Spotlight:
      return ui::iconToolHighlight();
    case ToolKind::Magnifier:
      return ui::icon({QStringLiteral("zoom-in"), QStringLiteral("edit-find")});
    case ToolKind::Watermark:
      return ui::iconToolText();
    case ToolKind::Eraser:
      return ui::icon(
          {QStringLiteral("draw-eraser"), QStringLiteral("edit-clear")});
    case ToolKind::Inpaint:
      return ui::icon(
          {QStringLiteral("tools-wizard"), QStringLiteral("edit-clear")});
  }
  return {};
}

// Uses standard QAction for overflow menu and keyboard navigation; hides icons
// on narrow windows to preserve text labels.
class EditorBar : public QToolBar {
public:
  explicit EditorBar(QWidget* parent) : QToolBar(parent) {
    setMovable(false);
    setIconSize(QSize(ui::spec::iconSize, ui::spec::iconSize));
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setStyleSheet(
        QStringLiteral("QToolBar { spacing: 2px; padding: 3px; }"
                       "QToolButton { border: 1px solid transparent; "
                       "border-radius: 5px; padding: 5px 7px; }"
                       "QToolButton:hover { background: palette(midlight); "
                       "color: palette(window-text); }"
                       "QToolButton:focus { border-color: palette(highlight); }"
                       "QToolButton:checked, QToolButton:pressed { background: "
                       "palette(highlight); "
                       "color: palette(highlighted-text); }"));
  }

protected:
  void resizeEvent(QResizeEvent* event) override {
    int preferred = 12;
    for (const QAction* action : actions()) {
      if (action->isVisible()) {
        preferred
            += action->isSeparator()
                   ? 8
                   : fontMetrics().horizontalAdvance(action->text()) + 24
                         + (action->icon().isNull() ? 0
                                                    : iconSize().width() + 6);
      }
    }
    setToolButtonStyle(width() < preferred ? Qt::ToolButtonTextOnly
                                           : Qt::ToolButtonTextBesideIcon);
    QToolBar::resizeEvent(event);
  }
};

bool isProject(const QString& path) {
  return path.endsWith(QStringLiteral(".pinpix"), Qt::CaseInsensitive)
         || path.endsWith(QStringLiteral(".pinkde"), Qt::CaseInsensitive);
}

QString projectFilter() {
  return i18n::tr("PinPix Project (*.pinpix)");
}

QString openProjectFilter() {
  return i18n::tr("PinPix Projects (*.pinpix *.pinkde)");
}

QImage exportPixels(const AnnotationCanvas* canvas) {
  const auto rendered = canvas->renderedImage();
  if (rendered.isNull() || rendered.textKeys().isEmpty()) { return rendered; }

  // External PNGs may carry text metadata; export only composited pixels and
  // color space.
  const auto rgb   = rendered.convertToFormat(QImage::Format_ARGB32);
  QImage     clean = QImage(rgb.constBits(),
                            rgb.width(),
                            rgb.height(),
                            rgb.bytesPerLine(),
                            rgb.format())
                         .copy();
  clean.setDevicePixelRatio(rendered.devicePixelRatio());
  clean.setColorSpace(rendered.colorSpace());
  return clean;
}

}  // namespace

EditorWindow::EditorWindow(const QImage&  image,
                           const QString& sourcePath,
                           QWidget*       parent)
    : EditorWindow(LayeredImage::flat(image), sourcePath, parent) {}

EditorWindow::EditorWindow(const LayeredImage& image,
                           const QString&      sourcePath,
                           QWidget*            parent)
    : QWidget(parent), m_sourcePath(sourcePath) {
  setAttribute(Qt::WA_DeleteOnClose, true);
  setWindowIcon(ui::appIcon());
  if (isProject(sourcePath)) { m_projectPath = sourcePath; }
  m_canvas = new AnnotationCanvas(this);
  m_canvas->setLayeredImage(image);
  m_cleanLayers = m_canvas->document().items();
  buildUi();

  connect(m_canvas, &AnnotationCanvas::documentChanged, this, [this] {
    m_dirty = m_canvas->document().items() != m_cleanLayers;
    refreshActions();
  });
  connect(m_canvas,
          &AnnotationCanvas::selectionChanged,
          this,
          &EditorWindow::refreshActions);
  connect(m_canvas,
          &AnnotationCanvas::statusMessage,
          this,
          &EditorWindow::setStatus);
  connect(m_canvas,
          &AnnotationCanvas::zoomChanged,
          this,
          &EditorWindow::updateZoomUi);
  connect(m_canvas,
          &AnnotationCanvas::panRequested,
          this,
          [this](const QPoint& delta) {
            auto* horizontal = m_scroll->horizontalScrollBar();
            auto* vertical   = m_scroll->verticalScrollBar();
            horizontal->setValue(horizontal->value() - delta.x());
            vertical->setValue(vertical->value() - delta.y());
          });

  setTool(image.layers.count() ? ToolKind::Select : ToolKind::Rectangle);
  updateZoomUi();
  const QSize avail = screen() ? screen()->availableSize() : QSize(1920, 1080);
  const QSize size  = image.displaySize();
  resize(qMin(avail.width() - 40, qMax(940, size.width() + 300)),
         qMin(avail.height() - 64, qMax(570, size.height() + 145)));
}

EditorWindow::~EditorWindow() {
  // Disconnect canvas signals before child destruction so QLineEdit FocusOut
  // does not fire into a half-destroyed window.
  if (m_canvas) {
    disconnect(m_canvas, nullptr, this, nullptr);
    if (m_panel) { disconnect(m_canvas, nullptr, m_panel, nullptr); }
  }
}

void EditorWindow::buildUi() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto* files = new EditorBar(this);
  files->setObjectName(QStringLiteral("editorFileBar"));
  layout->addWidget(files);
  auto* open = files->addAction(ui::icon(QStringLiteral("document-open")),
                                i18n::tr("Open Project"),
                                this,
                                &EditorWindow::openProjectDialog);
  open->setShortcut(QKeySequence::Open);
  m_saveAction      = files->addAction(ui::iconSave(),
                                       i18n::tr("Save Project"),
                                       this,
                                       [this] { chooseProjectPath(); });
  auto* exportImage = files->addAction(ui::iconSaveAs(),
                                       i18n::tr("Export Image"),
                                       this,
                                       &EditorWindow::chooseExportPath);
  exportImage->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
  exportImage->setToolTip(i18n::tr(
      "Export visible result only (Ctrl+Shift+S) · Quick Export Ctrl+Alt+S"));
  auto* quickExport = new QAction(this);
  quickExport->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+S")));
  connect(quickExport, &QAction::triggered, this, [this] {
    saveToDefaultPath();
  });
  addAction(quickExport);

  files->addSeparator();
  m_copyAction = files->addAction(ui::iconCopy(),
                                  i18n::tr("Copy Image"),
                                  this,
                                  &EditorWindow::copyToClipboard);
  m_pinAction
      = files->addAction(ui::icon(QStringLiteral("window-pin")),
                         i18n::tr("Pin to Desktop"),
                         this,
                         [this] {
                           if (finishEditing()) {
                             emit pinRequested(m_canvas->layeredImage());
                           }
                         });
  m_pinAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));
  m_applyAction = files->addAction(ui::icon(QStringLiteral("dialog-ok-apply")),
                                   i18n::tr("Apply to Pin"),
                                   this,
                                   [this] {
                                     if (!finishEditing()) { return; }
                                     m_dirty = false;
                                     emit applied(m_canvas->layeredImage());
                                     close();
                                   });
  m_applyAction->setShortcuts({QKeySequence(QStringLiteral("Ctrl+Return")),
                               QKeySequence(QStringLiteral("Ctrl+Enter"))});
  m_applyAction->setToolTip(
      i18n::tr("Update original pin and close editor (Ctrl+Enter)"));
  setApplyEnabled(false);

  files->addSeparator();
  m_undoAction = files->addAction(ui::iconUndo(),
                                  i18n::tr("Undo"),
                                  m_canvas,
                                  &AnnotationCanvas::undo);
  m_redoAction = files->addAction(ui::iconRedo(),
                                  i18n::tr("Redo"),
                                  m_canvas,
                                  &AnnotationCanvas::redo);
  m_layersAction
      = files->addAction(ui::icon(QStringLiteral("view-list-details")),
                         i18n::tr("Layers"));
  m_layersAction->setCheckable(true);
  m_layersAction->setChecked(true);

  auto* tools = new EditorBar(this);
  tools->setObjectName(QStringLiteral("editorToolBar"));
  layout->addWidget(tools);
  auto*          group   = new QActionGroup(this);
  const ToolKind kinds[] = {ToolKind::Select,
                            ToolKind::Arrow,
                            ToolKind::Rectangle,
                            ToolKind::Ellipse,
                            ToolKind::Pen,
                            ToolKind::Highlight,
                            ToolKind::Text,
                            ToolKind::Number,
                            ToolKind::Blur,
                            ToolKind::Mosaic};
  int            key     = 1;
  for (const auto kind : kinds) {
    if (kind == ToolKind::Arrow || kind == ToolKind::Blur) {
      tools->addSeparator();
    }
    auto* action
        = tools->addAction(toolIcon(kind), toolName(kind), this, [this, kind] {
            setTool(kind);
          });
    action->setCheckable(true);
    action->setShortcut(QKeySequence(QString::number(key++ % 10)));
    action->setToolTip(
        QStringLiteral("%1 (%2)").arg(toolName(kind),
                                      action->shortcut().toString()));
    group->addAction(action);
    m_tools.insert(int(kind), action);
  }
  tools->addSeparator();
  const ToolKind extraKinds[] = {ToolKind::Polyline,
                                 ToolKind::Spotlight,
                                 ToolKind::Magnifier,
                                 ToolKind::Watermark,
                                 ToolKind::Eraser,
                                 ToolKind::Inpaint};
  for (const auto kind : extraKinds) {
    auto* action
        = tools->addAction(toolIcon(kind), toolName(kind), this, [this, kind] {
            setTool(kind);
          });
    action->setCheckable(true);
    group->addAction(action);
    m_tools.insert(int(kind), action);
  }
  tools->addSeparator();
  auto* autoPii = tools->addAction(i18n::tr("Privacy Redact"),
                                   this,
                                   &EditorWindow::runAutoPrivacyMosaic);
  autoPii->setObjectName(QStringLiteral("autoPrivacyMosaic"));
  autoPii->setToolTip(
      i18n::tr("Locally detect emails, phone numbers, ID cards, bank cards, "
               "and avatars and add editable mosaic"));
  auto* rmBg = tools->addAction(i18n::tr("Remove Background"),
                                this,
                                &EditorWindow::runRemoveBackground);
  rmBg->setObjectName(QStringLiteral("removeBackground"));
  rmBg->setToolTip(
      i18n::tr("Automatically remove solid/light-gradient backgrounds to "
               "transparent PNG"));

  auto* body = new QHBoxLayout;
  body->setSpacing(0);
  m_scroll = new QScrollArea(this);
  m_scroll->setWidget(m_canvas);
  m_scroll->setWidgetResizable(true);
  m_scroll->setAlignment(Qt::AlignCenter);
  m_scroll->setFrameShape(QFrame::NoFrame);
  body->addWidget(m_scroll, 1);

  auto* side = new QScrollArea(this);
  side->setFrameShape(QFrame::NoFrame);
  side->setWidgetResizable(true);
  side->setBackgroundRole(QPalette::Window);
  m_panel = new LayerPanel(m_canvas, side);
  side->setWidget(m_panel);
  const int scrollbar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
  side->setFixedWidth(
      qMax(260, m_panel->minimumSizeHint().width() + scrollbar + 4));
  connect(m_layersAction, &QAction::toggled, side, &QWidget::setVisible);
  connect(m_panel, &LayerPanel::layerChosen, this, [this](int index) {
    if (!m_canvas->requireIdleGesture()) {
      refreshActions();
      return;
    }
    if (m_canvas->tool() != ToolKind::Select) { setTool(ToolKind::Select); }
    m_canvas->selectAnnotation(index);
  });
  body->addWidget(side);
  layout->addLayout(body, 1);

  auto* bottom = new QHBoxLayout;
  bottom->setContentsMargins(10, 0, 4, 0);
  m_status = new QLabel(this);
  m_status->setObjectName(QStringLiteral("editorStatus"));
  m_status->setTextFormat(Qt::PlainText);
  m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  bottom->addWidget(m_status, 1);
  m_zoomLabel = new QLabel(this);
  m_zoomLabel->setMinimumWidth(
      fontMetrics().horizontalAdvance(QStringLiteral("888%")));
  m_zoomLabel->setAlignment(Qt::AlignCenter);
  bottom->addWidget(m_zoomLabel);
  auto* zoomBar = new EditorBar(this);
  m_printAction = zoomBar->addAction(ui::icon(QStringLiteral("document-print")),
                                     i18n::tr("Print…"),
                                     this,
                                     &EditorWindow::print);
  auto* previewPrint = zoomBar->addAction(i18n::tr("Print Preview…"),
                                          this,
                                          &EditorWindow::printPreview);
  previewPrint->setObjectName(QStringLiteral("printPreview"));
  zoomBar->addSeparator();
  m_fitAction = zoomBar->addAction(ui::icon(QStringLiteral("zoom-fit-best")),
                                   i18n::tr("Fit to Window"),
                                   m_canvas,
                                   &AnnotationCanvas::zoomToFit);
  m_fitAction->setCheckable(true);
  m_fitAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));
  connect(m_fitAction, &QAction::triggered, this, &EditorWindow::updateZoomUi);
  auto* out = zoomBar->addAction(ui::icon(QStringLiteral("zoom-out")),
                                 i18n::tr("Zoom Out"),
                                 m_canvas,
                                 &AnnotationCanvas::zoomOut);
  out->setShortcut(QKeySequence(QStringLiteral("Ctrl+-")));
  auto* in = zoomBar->addAction(ui::icon(QStringLiteral("zoom-in")),
                                i18n::tr("Zoom In"),
                                m_canvas,
                                &AnnotationCanvas::zoomIn);
  in->setShortcuts({QKeySequence(QStringLiteral("Ctrl+=")),
                    QKeySequence(QStringLiteral("Ctrl++"))});
  auto* original = zoomBar->addAction(QStringLiteral("100%"),
                                      m_canvas,
                                      &AnnotationCanvas::zoomTo100);
  original->setShortcut(QKeySequence(QStringLiteral("Ctrl+1")));
  bottom->addWidget(zoomBar);
  layout->addLayout(bottom);
  reloadShortcuts();
  m_canvas->setFocus();
}

void EditorWindow::reloadShortcuts() {
  auto seqFor = [](const char* id) {
    const QString seq = ShortcutMap::sequenceFor(ShortcutMap::Context::Editor,
                                                 QString::fromLatin1(id));
    return seq.isEmpty() ? QKeySequence() : QKeySequence(seq);
  };
  const auto applyTip
      = [](QAction* act, const QString& base, const QKeySequence& ks) {
          if (!act) { return; }
          const QString label = ks.toString(QKeySequence::NativeText);
          act->setToolTip(label.isEmpty()
                              ? base
                              : QStringLiteral("%1 (%2)").arg(base, label));
        };

  if (m_saveAction) {
    const QKeySequence ks = seqFor("save");
    m_saveAction->setShortcut(ks);
    applyTip(
        m_saveAction,
        i18n::tr("Save editable project with original image and hidden layers"),
        ks);
  }
  if (m_copyAction) {
    const QKeySequence ks = seqFor("copy");
    m_copyAction->setShortcut(ks);
    applyTip(m_copyAction, i18n::tr("Copy visible result to clipboard"), ks);
  }
  if (m_printAction) {
    const QKeySequence ks = seqFor("print");
    m_printAction->setShortcut(ks);
    applyTip(
        m_printAction,
        i18n::tr("Print visible result; choose Print to File to save as PDF"),
        ks);
  }
  if (m_undoAction) { m_undoAction->setShortcut(seqFor("undo")); }
  if (m_redoAction) {
    const QString redoStr
        = ShortcutMap::sequenceFor(ShortcutMap::Context::Editor,
                                   QStringLiteral("redo"));
    if (redoStr == QLatin1String("Ctrl+Shift+Z")) {
      m_redoAction->setShortcuts(
          {QKeySequence(redoStr), QKeySequence(QStringLiteral("Ctrl+Y"))});
    } else {
      m_redoAction->setShortcut(redoStr.isEmpty() ? QKeySequence()
                                                  : QKeySequence(redoStr));
    }
  }
  if (m_layersAction) {
    const QKeySequence ks = seqFor("layers");
    m_layersAction->setShortcut(ks);
    applyTip(m_layersAction,
             i18n::tr("Show or hide style and layer panel"),
             ks);
  }
}

bool EditorWindow::finishEditing(QString* error) {
  // Layers commit on mouse release; reading the document mid-gesture would omit
  // an in-progress redaction.
  if (!m_canvas->requireIdleGesture(error)) { return false; }
  m_panel->finishEditing();
  m_canvas->finishTextEditing();
  return true;
}

void EditorWindow::setApplyEnabled(bool enabled) {
  m_pinAction->setVisible(!enabled);
  m_pinAction->setEnabled(!enabled);
  m_applyAction->setVisible(enabled);
  m_applyAction->setEnabled(enabled);
}

void EditorWindow::setStatus(const QString& message) {
  m_status->setText(message);
  m_status->setToolTip(message.toHtmlEscaped());
}

void EditorWindow::setTool(ToolKind tool) {
  if (!finishEditing()) {
    // QActionGroup toggles checked state before emitting triggered.
    refreshActions();
    return;
  }
  m_canvas->setTool(tool);
  if (tool == ToolKind::Select) {
    setStatus(
        i18n::tr("Drag annotations or handles; double-click text to edit"));
  } else if (tool == ToolKind::Text || tool == ToolKind::Number) {
    setStatus(i18n::tr("Click to place %1").arg(toolName(tool)));
  } else {
    setStatus(i18n::tr("Drag to draw %1").arg(toolName(tool)));
  }
  refreshActions();
}

void EditorWindow::updateZoomUi() {
  m_zoomLabel->setText(
      QStringLiteral("%1%").arg(qRound(m_canvas->zoom() * 100)));
  m_fitAction->setChecked(m_canvas->fitToWindow());
}

void EditorWindow::refreshActions() {
  m_undoAction->setEnabled(m_canvas->document().canUndo());
  m_redoAction->setEnabled(m_canvas->document().canRedo());
  m_tools.value(int(m_canvas->tool()))->setChecked(true);
  m_panel->refresh();
  const auto    size = m_canvas->layeredImage().displaySize();
  const QString name
      = QFileInfo(m_projectPath.isEmpty() ? m_sourcePath : m_projectPath)
            .fileName();
  setWindowTitle(
      i18n::tr("%1%2%3 × %4 — PinPix Editor")
          .arg(m_dirty ? QStringLiteral("* ") : QString(),
               name.isEmpty() ? QString() : name + QStringLiteral("   "))
          .arg(size.width())
          .arg(size.height()));
}

void EditorWindow::copyToClipboard() {
  if (!finishEditing()) { return; }
  QString      error;
  const QImage rendered = exportPixels(m_canvas);
  if (Clipboard::copyImage(rendered, &error)) {
    setStatus(i18n::tr("Copied %1×%2 to clipboard")
                  .arg(rendered.width())
                  .arg(rendered.height()));
    QTextStream(stdout) << "EDITOR_COPIED " << rendered.width() << "x"
                        << rendered.height() << "\n";
    emit copiedToClipboard();
  } else {
    setStatus(i18n::tr("Copy failed: %1").arg(error));
    QTextStream(stdout) << "EDITOR_COPY_ERROR " << error << "\n";
  }
}

QString EditorWindow::saveToDefaultPath() {
  if (!m_canvas->requireIdleGesture()) { return {}; }
  const QString path
      = m_savedPath.isEmpty() ? Settings().defaultSavePath() : m_savedPath;
  QString error;
  if (exportImageFile(path, &error)) { return path; }
  setStatus(i18n::tr("Export failed: %1").arg(error));
  QTextStream(stdout) << "EDITOR_SAVE_ERROR " << error << "\n";
  return {};
}

bool EditorWindow::exportImageFile(const QString& path, QString* error) {
  if (!finishEditing(error)) { return false; }
  const QFileInfo target(path);
  if (isProject(path) || isProject(target.canonicalFilePath())
      || (!m_projectPath.isEmpty() && target == QFileInfo(m_projectPath))) {
    if (error) {
      *error = i18n::tr(
          "Cannot overwrite a project with an image. Please choose a PNG, "
          "JPEG, or WebP file.");
    }
    return false;
  }
  const QImage rendered = exportPixels(m_canvas);
  if (!Settings::saveImage(path, rendered, error)) { return false; }
  m_savedPath = path;
  setStatus(i18n::tr("Exported %1%2")
                .arg(target.fileName(),
                     m_dirty ? i18n::tr(" · Layers unsaved") : QString()));
  QTextStream(stdout) << "EDITOR_SAVED " << path << " size=" << rendered.width()
                      << "x" << rendered.height() << "\n";
  emit savedTo(path);
  return true;
}

void EditorWindow::chooseExportPath() {
  if (!finishEditing()) { return; }
  const QString suggested
      = m_savedPath.isEmpty() ? Settings().defaultSavePath() : m_savedPath;
  QFileDialog dialog(
      this,
      i18n::tr("Export Image · Visible Result Only"),
      suggested,
      QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg);;WebP (*.webp);;BMP "
                     "(*.bmp);;TIFF (*.tif *.tiff);;AVIF (*.avif)"));
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setDefaultSuffix(QStringLiteral("png"));
  connect(
      &dialog,
      &QFileDialog::filterSelected,
      &dialog,
      [&dialog](const QString& filter) {
        dialog.setDefaultSuffix(
            filter.startsWith(QStringLiteral("JPEG"))   ? QStringLiteral("jpg")
            : filter.startsWith(QStringLiteral("WebP")) ? QStringLiteral("webp")
            : filter.startsWith(QStringLiteral("BMP"))  ? QStringLiteral("bmp")
            : filter.startsWith(QStringLiteral("TIFF")) ? QStringLiteral("tiff")
            : filter.startsWith(QStringLiteral("AVIF"))
                ? QStringLiteral("avif")
                : QStringLiteral("png"));
      });
  if (dialog.exec() != QDialog::Accepted) { return; }
  QString error;
  if (!exportImageFile(dialog.selectedFiles().value(0), &error)) {
    QMessageBox::warning(this, i18n::tr("Export Failed"), error);
  }
}

bool EditorWindow::saveProjectFile(const QString& path, QString* error) {
  if (!finishEditing(error)) { return false; }
  if (!isProject(path)) {
    if (error) { *error = i18n::tr("Project filename must end with .pinpix."); }
    return false;
  }
  if (!saveProject(path, m_canvas->layeredImage(), error)) { return false; }
  m_projectPath = path;
  m_cleanLayers = m_canvas->document().items();
  m_dirty       = false;
  refreshActions();
  setStatus(i18n::tr("Saved project %1").arg(QFileInfo(path).fileName()));
  return true;
}

bool EditorWindow::chooseProjectPath() {
  if (!finishEditing()) { return false; }
  const QString suggested
      = m_projectPath.isEmpty()
            ? Settings().defaultSavePath(QStringLiteral("pinpix"))
            : m_projectPath;
  QFileDialog dialog(this,
                     i18n::tr("Save Project · includes unredacted base image "
                              "and hidden annotations"),
                     suggested,
                     projectFilter());
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setDefaultSuffix(QStringLiteral("pinpix"));
  if (dialog.exec() != QDialog::Accepted) { return false; }
  QString error;
  if (saveProjectFile(dialog.selectedFiles().value(0), &error)) { return true; }
  QMessageBox::warning(this, i18n::tr("Failed to save project"), error);
  return false;
}

bool EditorWindow::openProjectFile(const QString& path, QString* error) {
  if (error) { error->clear(); }
  if (!confirmChanges(error)) { return false; }
  LayeredImage next;
  if (!loadProject(path, &next, error)) { return false; }
  {
    const QSignalBlocker block(m_canvas);
    m_canvas->setLayeredImage(next);
  }
  m_sourcePath  = path;
  m_projectPath = path;
  m_savedPath.clear();
  m_cleanLayers = m_canvas->document().items();
  m_dirty       = false;
  setTool(ToolKind::Select);
  updateZoomUi();
  setStatus(i18n::tr("Opened project %1").arg(QFileInfo(path).fileName()));
  return true;
}

void EditorWindow::openProjectDialog() {
  if (!finishEditing()) { return; }
  const QString path = QFileDialog::getOpenFileName(this,
                                                    i18n::tr("Open Project"),
                                                    m_projectPath,
                                                    openProjectFilter());
  if (path.isEmpty()) { return; }
  QString error;
  if (!openProjectFile(path, &error) && !error.isEmpty()) {
    QMessageBox::warning(this, i18n::tr("Failed to open project"), error);
  }
}

void EditorWindow::print() {
  if (!finishEditing()) { return; }
  const QSize size = m_canvas->layeredImage().displaySize();
  if (size.isEmpty()) {
    setStatus(i18n::tr("No printable image"));
    return;
  }

  QPrinter printer(QPrinter::HighResolution);
  printer.setDocName(QStringLiteral("PinPix"));
  printer.setPageOrientation(size.width() > size.height()
                                 ? QPageLayout::Landscape
                                 : QPageLayout::Portrait);
  QPrintDialog dialog(&printer, this);
  dialog.setWindowTitle(i18n::tr("Print image or save as PDF"));
  dialog.setOption(QAbstractPrintDialog::PrintToFile);
  dialog.setMinMax(1, 1);
  dialog.setOption(QAbstractPrintDialog::PrintPageRange, false);
  if (dialog.exec() != QDialog::Accepted) { return; }

  if (!m_canvas->requireIdleGesture()) { return; }
  if (!printImagePage(printer, m_canvas->renderedImage())
      || printer.printerState() == QPrinter::Error
      || printer.printerState() == QPrinter::Aborted) {
    QMessageBox::warning(this,
                         i18n::tr("Print Failed"),
                         i18n::tr("Failed to complete printing. Please check "
                                  "the printer or PDF save location."));
    return;
  }
  setStatus(printer.outputFormat() == QPrinter::PdfFormat
                ? i18n::tr("Saved PDF: %1")
                      .arg(QFileInfo(printer.outputFileName()).fileName())
                : i18n::tr("Print job submitted"));
}

void EditorWindow::printPreview() {
  if (!finishEditing()) { return; }
  const QImage rendered = exportPixels(m_canvas);
  if (rendered.isNull()) {
    setStatus(i18n::tr("No printable image"));
    return;
  }
  showPrintPreviewDialog(rendered, this);
}

void EditorWindow::runAutoPrivacyMosaic() {
  const int added = m_canvas->applyAutoPrivacyMosaic(true);
  setStatus(added > 0 ? i18n::tr("Added %1 privacy mosaic layer(s); adjust or "
                                 "delete individually")
                            .arg(added)
                      : i18n::tr("No obvious email addresses, phone numbers, "
                                 "ID numbers, or avatar regions detected"));
}

void EditorWindow::runRemoveBackground() {
  if (m_canvas->applyRemoveBackground(36)) {
    setStatus(i18n::tr(
        "Background removed; export as PNG/WebP to preserve transparency"));
  }
}

bool EditorWindow::confirmChanges(QString* error) {
  if (!finishEditing(error)) { return false; }
  if (!m_dirty) { return true; }

  QMessageBox box(QMessageBox::Question,
                  i18n::tr("Layers not saved yet"),
                  i18n::tr("Save current project?"),
                  QMessageBox::NoButton,
                  this);
  box.setInformativeText(i18n::tr(
      "Projects preserve the unredacted base image and hidden annotations. "
      "Exported images contain only the visible result."));
  auto* save
      = box.addButton(i18n::tr("Save Project…"), QMessageBox::AcceptRole);
  auto* discard = box.addButton(i18n::tr("Discard Changes"),
                                QMessageBox::DestructiveRole);
  auto* cancel  = box.addButton(i18n::tr("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(save);
  box.setEscapeButton(cancel);
  box.exec();
  return box.clickedButton() == discard
         || (box.clickedButton() == save && chooseProjectPath());
}

void EditorWindow::closeEvent(QCloseEvent* event) {
  if (!confirmChanges()) {
    event->ignore();
    return;
  }
  QTextStream(stdout) << "EDITOR_CLOSED dirty=" << (m_dirty ? 1 : 0)
                      << " saved="
                      << (m_savedPath.isEmpty() ? QStringLiteral("(none)")
                                                : m_savedPath)
                      << "\n";
  event->accept();
}

}  // namespace pinpix
