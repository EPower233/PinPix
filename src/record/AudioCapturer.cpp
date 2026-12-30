#ifdef _WIN32
#include "record/AudioCapturer.h"

namespace pinpix {

AudioCapturer::AudioCapturer(QObject* parent) : QObject(parent) {}
AudioCapturer::~AudioCapturer() = default;
bool AudioCapturer::pactlAvailable() { return false; }
QVector<AudioSourceInfo> AudioCapturer::listSources() { return {}; }
QString AudioCapturer::defaultSystemMonitor() { return {}; }
QString AudioCapturer::defaultMicrophone() { return {}; }
QStringList AudioCapturer::buildCaptureArgs(const AudioCaptureConfig&,
                                            const QString&) { return {}; }
bool AudioCapturer::start(const AudioCaptureConfig&, const QString&,
                          QString* error) {
  if (error) {
    *error = QStringLiteral("Audio capture is unavailable in this Windows build.");
  }
  return false;
}
bool AudioCapturer::pause() { return false; }
bool AudioCapturer::resume() { return false; }
void AudioCapturer::stop() {}
void AudioCapturer::abort() {}

}  // namespace pinpix

#else
#include "record/AudioCapturer.h"

#include "i18n/I18n.h"
#include "record/GifEncoder.h"
#include "util/Log.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace pinpix {

namespace {
QString pactlPath() {
  return QStandardPaths::findExecutable(QStringLiteral("pactl"));
}

QString runPactl(const QStringList& args) {
  const QString bin = pactlPath();
  if (bin.isEmpty()) { return {}; }
  QProcess p;
  p.start(bin, args);
  if (!p.waitForFinished(800) || p.exitStatus() != QProcess::NormalExit
      || p.exitCode() != 0) {
    return {};
  }
  return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}
}  // namespace

AudioCapturer::AudioCapturer(QObject* parent) : QObject(parent) {}

AudioCapturer::~AudioCapturer() {
  abort();
}

bool AudioCapturer::pactlAvailable() {
  return !pactlPath().isEmpty();
}

QVector<AudioSourceInfo> AudioCapturer::listSources() {
  QVector<AudioSourceInfo> out;
  const QString            raw = runPactl({QStringLiteral("list"),
                                           QStringLiteral("short"),
                                           QStringLiteral("sources")});
  if (raw.isEmpty()) { return out; }
  for (const QString& line : raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList cols = line.split(QLatin1Char('\t'), Qt::SkipEmptyParts);
    if (cols.size() < 2) { continue; }
    AudioSourceInfo info;
    info.name        = cols.at(1).trimmed();
    info.isMonitor   = info.name.endsWith(QLatin1String(".monitor"));
    info.description = info.isMonitor
                           ? i18n::tr("System Audio (%1)").arg(info.name)
                           : i18n::tr("Microphone (%1)").arg(info.name);
    out.append(info);
  }
  return out;
}

QString AudioCapturer::defaultSystemMonitor() {
  const QString sink = runPactl({QStringLiteral("get-default-sink")});
  if (!sink.isEmpty()) { return sink + QStringLiteral(".monitor"); }
  for (const auto& src : listSources()) {
    if (src.isMonitor) { return src.name; }
  }
  return {};
}

QString AudioCapturer::defaultMicrophone() {
  const QString src = runPactl({QStringLiteral("get-default-source")});
  if (!src.isEmpty() && !src.endsWith(QLatin1String(".monitor"))) {
    return src;
  }
  for (const auto& item : listSources()) {
    if (!item.isMonitor) { return item.name; }
  }
  return {};
}

QStringList AudioCapturer::buildCaptureArgs(const AudioCaptureConfig& config,
                                            const QString& outputPath) {
  const QString sysSrc
      = config.captureSystem
            ? (config.systemSource.isEmpty() ? QStringLiteral("default.monitor")
                                             : config.systemSource)
            : QString();
  const QString micSrc = config.captureMic ? (config.micSource.isEmpty()
                                                  ? QStringLiteral("default")
                                                  : config.micSource)
                                           : QString();
  if (sysSrc.isEmpty() && micSrc.isEmpty()) { return {}; }

  QStringList  args{QStringLiteral("-hide_banner"),
                    QStringLiteral("-loglevel"),
                    QStringLiteral("error")};
  const double sysVol = qBound(0.0, config.systemVolume, 2.0);
  const double micVol = qBound(0.0, config.micVolume, 2.0);

  if (!sysSrc.isEmpty() && !micSrc.isEmpty()) {
    args << QStringLiteral("-f") << QStringLiteral("pulse")
         << QStringLiteral("-i") << sysSrc << QStringLiteral("-f")
         << QStringLiteral("pulse") << QStringLiteral("-i") << micSrc
         << QStringLiteral("-filter_complex")
         << QStringLiteral(
                "[0:a]volume=%1[a0];[1:a]volume=%2[a1];[a0][a1]amix=inputs=2:"
                "duration=longest:dropout_transition=0[aout]")
                .arg(sysVol, 0, 'f', 2)
                .arg(micVol, 0, 'f', 2)
         << QStringLiteral("-map") << QStringLiteral("[aout]");
  } else if (!sysSrc.isEmpty()) {
    args << QStringLiteral("-f") << QStringLiteral("pulse")
         << QStringLiteral("-i") << sysSrc;
    if (!qFuzzyCompare(sysVol, 1.0)) {
      args << QStringLiteral("-af")
           << QStringLiteral("volume=%1").arg(sysVol, 0, 'f', 2);
    }
  } else {
    args << QStringLiteral("-f") << QStringLiteral("pulse")
         << QStringLiteral("-i") << micSrc;
    if (!qFuzzyCompare(micVol, 1.0)) {
      args << QStringLiteral("-af")
           << QStringLiteral("volume=%1").arg(micVol, 0, 'f', 2);
    }
  }

  args << QStringLiteral("-c:a") << QStringLiteral("pcm_s16le")
       << QStringLiteral("-ar") << QStringLiteral("48000")
       << QStringLiteral("-ac") << QStringLiteral("2") << QStringLiteral("-y")
       << outputPath;
  return args;
}

bool AudioCapturer::startSegment(const QString& segmentPath, QString* error) {
  const QStringList args = buildCaptureArgs(m_resolvedConfig, segmentPath);
  if (args.isEmpty()) { return false; }
  QDir().mkpath(QFileInfo(segmentPath).absolutePath());

  m_process = std::make_unique<QProcess>();
  m_process->setProgram(GifEncoder::ffmpegPath());
  m_process->setArguments(args);
  m_process->start();
  if (!m_process->waitForStarted(3000)) {
    if (error) {
      *error = i18n::tr("Failed to start audio capture: %1")
                   .arg(m_process->errorString());
    }
    m_process.reset();
    return false;
  }
  m_currentSegmentPath = segmentPath;
  return true;
}

void AudioCapturer::stopCurrentProcess() {
  if (!m_process) { return; }
  if (m_process->state() != QProcess::NotRunning) {
    // Send 'q' so ffmpeg flushes and finalizes the WAV header cleanly.
    m_process->write("q\n");
    m_process->closeWriteChannel();
    if (!m_process->waitForFinished(3000)) {
      m_process->terminate();
      if (!m_process->waitForFinished(1500)) {
        m_process->kill();
        m_process->waitForFinished(1000);
      }
    }
  }
  m_process.reset();
  if (!m_currentSegmentPath.isEmpty()) {
    if (QFileInfo(m_currentSegmentPath).size() > 44) {
      m_segments.append(m_currentSegmentPath);
    } else {
      QFile::remove(m_currentSegmentPath);
    }
    m_currentSegmentPath.clear();
  }
}

bool AudioCapturer::start(const AudioCaptureConfig& config,
                          const QString&            outputPath,
                          QString*                  error) {
  abort();
  if (!config.captureSystem && !config.captureMic) { return false; }
  if (!GifEncoder::ffmpegAvailable()) {
    if (error) { *error = i18n::tr("Audio recording requires system ffmpeg"); }
    return false;
  }

  AudioCaptureConfig resolved = config;
  if (resolved.captureSystem && resolved.systemSource.isEmpty()) {
    resolved.systemSource = defaultSystemMonitor();
  }
  if (resolved.captureMic && resolved.micSource.isEmpty()) {
    resolved.micSource = defaultMicrophone();
  }
  if (resolved.captureSystem && resolved.systemSource.isEmpty()) {
    resolved.captureSystem = false;
  }
  if (resolved.captureMic && resolved.micSource.isEmpty()) {
    resolved.captureMic = false;
  }
  if (!resolved.captureSystem && !resolved.captureMic) {
    if (error) {
      *error = i18n::tr(
          "No available PulseAudio / PipeWire audio sources detected");
    }
    return false;
  }

  m_resolvedConfig = resolved;
  m_outputPath     = outputPath;
  m_segments.clear();
  m_activeSession = false;
  m_paused        = false;

  const QString firstSeg = m_outputPath + QStringLiteral(".seg0.wav");
  if (!startSegment(firstSeg, error)) {
    m_outputPath.clear();
    return false;
  }
  m_activeSession = true;
  SS_INFO() << "[audio] Audio capture started ->" << m_outputPath;
  return true;
}

bool AudioCapturer::pause() {
  if (m_paused || !isActive()) { return false; }
  stopCurrentProcess();
  m_paused = true;
  SS_INFO() << "[audio] Audio capture paused (segments:" << m_segments.size()
            << ")";
  return true;
}

bool AudioCapturer::resume() {
  if (!m_paused || !m_activeSession || m_outputPath.isEmpty()) { return false; }
  const QString nextSeg
      = m_outputPath + QStringLiteral(".seg%1.wav").arg(m_segments.size());
  QString err;
  if (!startSegment(nextSeg, &err)) {
    SS_WARN() << "[audio] Failed to resume audio capture:" << err;
    return false;
  }
  m_paused = false;
  SS_INFO() << "[audio] Audio capture resumed ->" << nextSeg;
  return true;
}

void AudioCapturer::stop() {
  if (!m_activeSession) { return; }
  m_activeSession = false;
  stopCurrentProcess();
  m_paused = false;
  if (m_outputPath.isEmpty()) { return; }

  if (m_segments.isEmpty()) {
    QFile::remove(m_outputPath);
    m_outputPath.clear();
    return;
  }
  if (m_segments.size() == 1) {
    QFile::remove(m_outputPath);
    if (!QFile::rename(m_segments.first(), m_outputPath)) {
      QFile::copy(m_segments.first(), m_outputPath);
      QFile::remove(m_segments.first());
    }
    m_segments.clear();
    return;
  }

  // Concatenate paused/resumed segments losslessly to match effective video
  // duration.
  const QString listPath = m_outputPath + QStringLiteral(".concat.txt");
  {
    QFile lf(listPath);
    if (lf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      for (const QString& seg : std::as_const(m_segments)) {
        QString escaped = seg;
        escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        lf.write(QStringLiteral("file '%1'\n").arg(escaped).toUtf8());
      }
    }
  }
  QProcess concat;
  concat.start(GifEncoder::ffmpegPath(),
               {QStringLiteral("-hide_banner"),
                QStringLiteral("-loglevel"),
                QStringLiteral("error"),
                QStringLiteral("-f"),
                QStringLiteral("concat"),
                QStringLiteral("-safe"),
                QStringLiteral("0"),
                QStringLiteral("-i"),
                listPath,
                QStringLiteral("-c"),
                QStringLiteral("copy"),
                QStringLiteral("-y"),
                m_outputPath});
  concat.waitForFinished(15000);
  QFile::remove(listPath);
  for (const QString& seg : std::as_const(m_segments)) { QFile::remove(seg); }
  m_segments.clear();
  if (QFileInfo(m_outputPath).size() <= 44) {
    QFile::remove(m_outputPath);
    m_outputPath.clear();
  }
}

void AudioCapturer::abort() {
  const bool wasActive = m_activeSession;
  m_activeSession      = false;
  if (m_process) {
    if (m_process->state() != QProcess::NotRunning) {
      m_process->kill();
      m_process->waitForFinished(1500);
    }
    m_process.reset();
  }
  m_paused = false;
  if (!m_currentSegmentPath.isEmpty()) {
    QFile::remove(m_currentSegmentPath);
    m_currentSegmentPath.clear();
  }
  for (const QString& seg : std::as_const(m_segments)) { QFile::remove(seg); }
  m_segments.clear();
  if (!m_outputPath.isEmpty()) {
    // Only delete outputPath while this session still owns an in-flight
    // capture. Once stop() finalizes the WAV, ownership belongs to the
    // recorder/recovery flow so later abort()/destruction never wipes it.
    if (wasActive) { QFile::remove(m_outputPath); }
    m_outputPath.clear();
  }
}

}  // namespace pinpix
#endif  // _WIN32
