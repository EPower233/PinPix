#pragma once

#include "editor/AnnotationCanvas.h"

#include <QHash>
#include <QWidget>

class QAction;
class QLabel;
class QScrollArea;

namespace pinpix {

class LayerPanel;

class EditorWindow : public QWidget {
  Q_OBJECT

public:
  explicit EditorWindow(const QImage&  image,
                        const QString& sourcePath = QString(),
                        QWidget*       parent     = nullptr);
  explicit EditorWindow(const LayeredImage& image,
                        const QString&      sourcePath,
                        QWidget*            parent = nullptr);
  ~EditorWindow() override;

  QString           savedPath() const { return m_savedPath; }
  QString           projectPath() const { return m_projectPath; }
  bool              hasUnsavedChanges() const { return m_dirty; }
  AnnotationCanvas* canvas() const { return m_canvas; }
  void              setApplyEnabled(bool enabled);
  void              reloadShortcuts();

  /// Tracks project and image export paths separately; exporting an image does
  /// not clear unsaved layer state.
  QString saveToDefaultPath();
  bool    exportImageFile(const QString& path, QString* error = nullptr);
  bool    saveProjectFile(const QString& path, QString* error = nullptr);
  bool    openProjectFile(const QString& path, QString* error = nullptr);

signals:
  void savedTo(const QString& path);
  void copiedToClipboard();
  void applied(const LayeredImage& image);
  void pinRequested(const LayeredImage& image);

protected:
  void closeEvent(QCloseEvent* event) override;

private:
  void               buildUi();
  [[nodiscard]] bool finishEditing(QString* error = nullptr);
  void               refreshActions();
  void               setStatus(const QString& message);
  void               chooseExportPath();
  bool               chooseProjectPath();
  void               openProjectDialog();
  bool               confirmChanges(QString* error = nullptr);
  void               print();
  void               printPreview();
  void               runAutoPrivacyMosaic();
  void               runRemoveBackground();
  void               copyToClipboard();
  void               setTool(ToolKind tool);
  void               updateZoomUi();

  AnnotationCanvas*    m_canvas = nullptr;
  LayerPanel*          m_panel  = nullptr;
  QHash<int, QAction*> m_tools;
  QScrollArea*         m_scroll       = nullptr;
  QAction*             m_fitAction    = nullptr;
  QLabel*              m_zoomLabel    = nullptr;
  QAction*             m_saveAction   = nullptr;
  QAction*             m_copyAction   = nullptr;
  QAction*             m_printAction  = nullptr;
  QAction*             m_layersAction = nullptr;
  QAction*             m_undoAction   = nullptr;
  QAction*             m_redoAction   = nullptr;
  QAction*             m_applyAction  = nullptr;
  QAction*             m_pinAction    = nullptr;
  QLabel*              m_status       = nullptr;
  QString              m_sourcePath;
  QString              m_savedPath;
  QString              m_projectPath;
  QVector<Annotation>  m_cleanLayers;
  bool                 m_dirty = false;
};

}  // namespace pinpix
