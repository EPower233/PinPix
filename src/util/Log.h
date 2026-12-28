// Lightweight logger: writes directly to stderr while keeping QDebug formatting
// conventions
//
// Note: Qt filters out qInfo by default, leaving stderr blank while
// Wayland/KWin failures tend to fail silently, so this writes explicitly to
// stderr. Supports both SS_INFO() << "msg"; and SS_INFO("msg");
#pragma once

#include <QDebug>
#include <QString>

#include <cstdio>

namespace pinpix {

inline void logLine(const char* level, const QString& message) {
  std::fprintf(stderr, "[%s] %s\n", level, qUtf8Printable(message));
  std::fflush(stderr);
}

class LogStream {
public:
  explicit LogStream(const char* level) : m_level(level), m_debug(&m_message) {}

  ~LogStream() { logLine(m_level, m_message); }

  template <typename T>
  LogStream& operator<<(const T& value) {
    m_debug << value;
    return *this;
  }

private:
  const char* m_level;
  QString     m_message;
  QDebug      m_debug;
};

}  // namespace pinpix

#define SS_INFO(...) pinpix::LogStream("info") __VA_OPT__(<<) __VA_ARGS__
#define SS_WARN(...) pinpix::LogStream("warn") __VA_OPT__(<<) __VA_ARGS__
