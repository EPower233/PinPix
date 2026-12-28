#include "ai/OnnxRuntimeLoader.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QMutexLocker>
#include <QStandardPaths>

namespace pinpix::ort {

namespace {
template <typename Fn>
Fn ortSlot(const OrtApi* api, int index) {
  const void* const* vtable = reinterpret_cast<const void* const*>(api);
  return reinterpret_cast<Fn>(const_cast<void*>(vtable[index]));
}
}  // namespace

Runtime& runtime() {
  static Runtime instance;
  return instance;
}

QString Runtime::modelsRootDir() {
  const QString env = qEnvironmentVariable("PINPIX_MODELS_DIR");
  if (!env.isEmpty()) { return env; }
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
         + QStringLiteral("/models");
}

QString Runtime::sha256OfFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) { return {}; }
  QCryptographicHash h(QCryptographicHash::Sha256);
  if (!h.addData(&f)) { return {}; }
  return QString::fromLatin1(h.result().toHex());
}

QString Runtime::checkStatus(OrtStatus* st) const {
  if (!st) { return {}; }
  const QString msg = GetErrorMessage ? QString::fromUtf8(GetErrorMessage(st))
                                      : QStringLiteral("ONNX Runtime error");
  if (ReleaseStatus) { ReleaseStatus(st); }
  return msg;
}

QStringList Runtime::candidateLibraryPaths() const {
  QStringList   out;
  const QString envPath = qEnvironmentVariable("PINPIX_ONNXRUNTIME_LIB");
  if (!envPath.isEmpty()) { out << envPath; }
  out << QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
             + QStringLiteral("/lib/libonnxruntime.so");
  out << QStringLiteral("libonnxruntime.so")
      << QStringLiteral("libonnxruntime.so.1")
      << QStringLiteral("libonnxruntime.so.1.23")
      << QStringLiteral("libonnxruntime.so.1.22")
      << QStringLiteral("libonnxruntime.so.1.21")
      << QStringLiteral("libonnxruntime.so.1.20")
      << QStringLiteral("libonnxruntime.so.1.19")
      << QStringLiteral("libonnxruntime.so.1.18")
      << QStringLiteral("libonnxruntime.so.1.17")
      << QStringLiteral("libonnxruntime.so.1.16");

  const QStringList pyDirs{
      QStringLiteral("/usr/lib/python3/dist-packages/onnxruntime/capi"),
      QDir::homePath() + QStringLiteral("/.local/lib"),
  };
  for (const QString& baseDir : pyDirs) {
    QDir d(baseDir);
    if (!d.exists()) { continue; }
    for (const QString& f :
         d.entryList({QStringLiteral("libonnxruntime.so*")}, QDir::Files)) {
      out << d.filePath(f);
    }
    for (const QString& py : d.entryList({QStringLiteral("python3*")},
                                         QDir::Dirs | QDir::NoDotAndDotDot)) {
      QDir capi(
          d.filePath(py + QStringLiteral("/site-packages/onnxruntime/capi")));
      if (capi.exists()) {
        for (const QString& f :
             capi.entryList({QStringLiteral("libonnxruntime.so*")},
                            QDir::Files)) {
          out << capi.filePath(f);
        }
      }
    }
  }
  return out;
}

bool Runtime::ensureLoaded() {
  QMutexLocker lock(&m_loadMutex);
  if (api) { return true; }

  for (const QString& candidate : candidateLibraryPaths()) {
    m_lib.setFileName(candidate);
    if (!m_lib.load()) { continue; }
    auto getBase = reinterpret_cast<const OrtApiBase* (*)()>(
        m_lib.resolve("OrtGetApiBase"));
    if (!getBase) {
      m_lib.unload();
      continue;
    }
    base = getBase();
    if (!base || !base->GetApi) {
      m_lib.unload();
      continue;
    }
    for (uint32_t ver : {14u, 12u, 10u, 8u, 1u}) {
      api = base->GetApi(ver);
      if (api) { break; }
    }
    if (!api) {
      m_lib.unload();
      continue;
    }
    m_libraryPath   = m_lib.fileName();
    m_versionString = base->GetVersionString
                          ? QString::fromUtf8(base->GetVersionString())
                          : QString();

    GetErrorMessage      = ortSlot<decltype(GetErrorMessage)>(api, 2);
    CreateEnv            = ortSlot<decltype(CreateEnv)>(api, 3);
    CreateSession        = ortSlot<decltype(CreateSession)>(api, 7);
    Run                  = ortSlot<decltype(Run)>(api, 9);
    CreateSessionOptions = ortSlot<decltype(CreateSessionOptions)>(api, 10);
    SetSessionGraphOptimizationLevel
        = ortSlot<decltype(SetSessionGraphOptimizationLevel)>(api, 23);
    SetIntraOpNumThreads  = ortSlot<decltype(SetIntraOpNumThreads)>(api, 24);
    SessionGetInputCount  = ortSlot<decltype(SessionGetInputCount)>(api, 30);
    SessionGetOutputCount = ortSlot<decltype(SessionGetOutputCount)>(api, 31);
    SessionGetInputTypeInfo
        = ortSlot<decltype(SessionGetInputTypeInfo)>(api, 33);
    SessionGetOutputTypeInfo
        = ortSlot<decltype(SessionGetOutputTypeInfo)>(api, 34);
    SessionGetInputName  = ortSlot<decltype(SessionGetInputName)>(api, 36);
    SessionGetOutputName = ortSlot<decltype(SessionGetOutputName)>(api, 37);
    CreateTensorWithDataAsOrtValue
        = ortSlot<decltype(CreateTensorWithDataAsOrtValue)>(api, 49);
    GetTensorMutableData = ortSlot<decltype(GetTensorMutableData)>(api, 51);
    CastTypeInfoToTensorInfo
        = ortSlot<decltype(CastTypeInfoToTensorInfo)>(api, 55);
    GetDimensionsCount    = ortSlot<decltype(GetDimensionsCount)>(api, 61);
    GetDimensions         = ortSlot<decltype(GetDimensions)>(api, 62);
    GetTensorTypeAndShape = ortSlot<decltype(GetTensorTypeAndShape)>(api, 65);
    CreateCpuMemoryInfo   = ortSlot<decltype(CreateCpuMemoryInfo)>(api, 69);
    AllocatorFree         = ortSlot<decltype(AllocatorFree)>(api, 76);
    GetAllocatorWithDefaultOptions
        = ortSlot<decltype(GetAllocatorWithDefaultOptions)>(api, 78);
    ReleaseEnv        = ortSlot<decltype(ReleaseEnv)>(api, 92);
    ReleaseStatus     = ortSlot<decltype(ReleaseStatus)>(api, 93);
    ReleaseMemoryInfo = ortSlot<decltype(ReleaseMemoryInfo)>(api, 94);
    ReleaseSession    = ortSlot<decltype(ReleaseSession)>(api, 95);
    ReleaseValue      = ortSlot<decltype(ReleaseValue)>(api, 96);
    ReleaseTypeInfo   = ortSlot<decltype(ReleaseTypeInfo)>(api, 98);
    ReleaseTensorTypeAndShapeInfo
        = ortSlot<decltype(ReleaseTensorTypeAndShapeInfo)>(api, 99);
    ReleaseSessionOptions = ortSlot<decltype(ReleaseSessionOptions)>(api, 100);
    SessionGetModelMetadata
        = ortSlot<decltype(SessionGetModelMetadata)>(api, 111);
    ModelMetadataLookupCustomMetadataMap
        = ortSlot<decltype(ModelMetadataLookupCustomMetadataMap)>(api, 116);
    ReleaseModelMetadata = ortSlot<decltype(ReleaseModelMetadata)>(api, 118);

    SS_INFO() << "[onnx-runtime] loaded" << m_libraryPath
              << "version=" << m_versionString;
    return true;
  }
  return false;
}

OrtEnv* Runtime::sharedEnv(QString* error) {
  if (!ensureLoaded()) {
    if (error) { *error = i18n::tr("libonnxruntime.so not detected"); }
    return nullptr;
  }
  QMutexLocker lock(&m_loadMutex);
  if (!m_sharedEnv) {
    const QString err
        = checkStatus(CreateEnv(kLoggingLevelError, "PinPix", &m_sharedEnv));
    if (!err.isEmpty()) {
      if (error) { *error = err; }
      m_sharedEnv = nullptr;
      return nullptr;
    }
  }
  return m_sharedEnv;
}

OrtMemoryInfo* Runtime::sharedCpuMemInfo(QString* error) {
  if (!ensureLoaded()) {
    if (error) { *error = i18n::tr("libonnxruntime.so not detected"); }
    return nullptr;
  }
  QMutexLocker lock(&m_loadMutex);
  if (!m_sharedMemInfo) {
    const QString err = checkStatus(CreateCpuMemoryInfo(kArenaAllocator,
                                                        kMemTypeDefault,
                                                        &m_sharedMemInfo));
    if (!err.isEmpty()) {
      if (error) { *error = err; }
      m_sharedMemInfo = nullptr;
      return nullptr;
    }
  }
  return m_sharedMemInfo;
}

OrtSession* Runtime::createSession(const QString& onnxPath,
                                   int            intraOpThreads,
                                   QString*       error) {
  OrtEnv* env = sharedEnv(error);
  if (!env) { return nullptr; }
  OrtSessionOptions* opts = nullptr;
  if (const QString err = checkStatus(CreateSessionOptions(&opts));
      !err.isEmpty()) {
    if (error) { *error = err; }
    return nullptr;
  }
  checkStatus(SetIntraOpNumThreads(opts, qBound(1, intraOpThreads, 8)));
  checkStatus(SetSessionGraphOptimizationLevel(opts, kEnableAll));

  OrtSession*      session   = nullptr;
  const QByteArray pathBytes = QFile::encodeName(onnxPath);
  const QString    err
      = checkStatus(CreateSession(env, pathBytes.constData(), opts, &session));
  ReleaseSessionOptions(opts);
  if (!err.isEmpty()) {
    if (error) {
      *error
          = i18n::tr("Failed to load ONNX model (%1): %2").arg(onnxPath, err);
    }
    return nullptr;
  }
  return session;
}

QString Runtime::readSessionNames(const OrtSession*         sess,
                                  bool                      inputs,
                                  std::vector<std::string>& out) const {
  out.clear();
  if (!loaded() || !sess) { return i18n::tr("Invalid ONNX session"); }
  OrtAllocator* alloc = nullptr;
  if (const QString err = checkStatus(GetAllocatorWithDefaultOptions(&alloc));
      !err.isEmpty()) {
    return err;
  }
  size_t     count = 0;
  OrtStatus* st    = inputs ? SessionGetInputCount(sess, &count)
                            : SessionGetOutputCount(sess, &count);
  if (const QString err = checkStatus(st); !err.isEmpty()) { return err; }
  out.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    char* name = nullptr;
    st         = inputs ? SessionGetInputName(sess, i, alloc, &name)
                        : SessionGetOutputName(sess, i, alloc, &name);
    if (const QString err = checkStatus(st); !err.isEmpty()) { return err; }
    out.emplace_back(name ? name : "");
    if (name) { checkStatus(AllocatorFree(alloc, name)); }
  }
  return {};
}

QVector<int64_t> Runtime::sessionInputShape(const OrtSession* sess,
                                            size_t            index,
                                            QString*          error) const {
  QVector<int64_t> dims;
  if (!loaded() || !sess) {
    if (error) { *error = i18n::tr("Invalid ONNX session"); }
    return dims;
  }
  OrtTypeInfo* typeInfo = nullptr;
  if (const QString err
      = checkStatus(SessionGetInputTypeInfo(sess, index, &typeInfo));
      !err.isEmpty()) {
    if (error) { *error = err; }
    return dims;
  }
  const OrtTensorTypeAndShapeInfo* tensorInfo = nullptr;
  if (const QString err
      = checkStatus(CastTypeInfoToTensorInfo(typeInfo, &tensorInfo));
      !err.isEmpty() || !tensorInfo) {
    ReleaseTypeInfo(typeInfo);
    if (error) {
      *error = err.isEmpty() ? i18n::tr("Input is not a tensor type") : err;
    }
    return dims;
  }
  size_t rank = 0;
  checkStatus(GetDimensionsCount(tensorInfo, &rank));
  if (rank > 0) {
    dims.resize(int(rank));
    checkStatus(GetDimensions(tensorInfo, dims.data(), rank));
  }
  ReleaseTypeInfo(typeInfo);
  return dims;
}

QVector<int64_t> Runtime::valueShape(const OrtValue* value,
                                     QString*        error) const {
  QVector<int64_t> dims;
  if (!loaded() || !value) {
    if (error) { *error = i18n::tr("Invalid ONNX tensor"); }
    return dims;
  }
  OrtTensorTypeAndShapeInfo* info = nullptr;
  if (const QString err = checkStatus(GetTensorTypeAndShape(value, &info));
      !err.isEmpty()) {
    if (error) { *error = err; }
    return dims;
  }
  size_t rank = 0;
  checkStatus(GetDimensionsCount(info, &rank));
  if (rank > 0) {
    dims.resize(int(rank));
    checkStatus(GetDimensions(info, dims.data(), rank));
  }
  ReleaseTensorTypeAndShapeInfo(info);
  return dims;
}

QString Runtime::readCustomMetadata(const OrtSession* sess,
                                    const char*       key,
                                    QString*          error) const {
  if (!loaded() || !sess || !key) { return {}; }
  OrtAllocator* alloc = nullptr;
  if (const QString err = checkStatus(GetAllocatorWithDefaultOptions(&alloc));
      !err.isEmpty()) {
    if (error) { *error = err; }
    return {};
  }
  OrtModelMetadata* meta = nullptr;
  if (const QString err = checkStatus(SessionGetModelMetadata(sess, &meta));
      !err.isEmpty() || !meta) {
    if (error) { *error = err; }
    return {};
  }
  char*         val = nullptr;
  const QString err = checkStatus(
      ModelMetadataLookupCustomMetadataMap(meta, alloc, key, &val));
  ReleaseModelMetadata(meta);
  if (!err.isEmpty()) {
    if (error) { *error = err; }
    return {};
  }
  QString out;
  if (val) {
    out = QString::fromUtf8(val);
    checkStatus(AllocatorFree(alloc, val));
  }
  return out;
}

}  // namespace pinpix::ort
