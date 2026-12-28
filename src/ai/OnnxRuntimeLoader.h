// Runtime dynamic loader for ONNX Runtime (zero compile-time dependency).
//
// Loads libonnxruntime.so via QLibrary and invokes frozen ORT C API vtable
// slots (v1..v23) shared by formula OCR, PP-OCRv4, background removal, and LaMa
// inpainting.
#pragma once

#include <QLibrary>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pinpix::ort {

struct OrtEnv;
struct OrtStatus;
struct OrtMemoryInfo;
struct OrtSession;
struct OrtValue;
struct OrtRunOptions;
struct OrtTypeInfo;
struct OrtTensorTypeAndShapeInfo;
struct OrtSessionOptions;
struct OrtAllocator;
struct OrtModelMetadata;
struct OrtApi;

struct OrtApiBase {
  const OrtApi* (*GetApi)(uint32_t version);
  const char* (*GetVersionString)(void);
};

inline constexpr int kLoggingLevelError = 3;
inline constexpr int kEnableAll         = 99;
inline constexpr int kArenaAllocator    = 1;
inline constexpr int kMemTypeDefault    = 0;
inline constexpr int kTensorFloat       = 1;
inline constexpr int kTensorInt64       = 7;

class Runtime {
public:
  Runtime()  = default;
  ~Runtime() = default;

  /// Thread-safely probes and loads libonnxruntime.so once.
  bool    ensureLoaded();
  bool    loaded() const { return api != nullptr; }
  QString libraryPath() const { return m_libraryPath; }
  QString versionString() const { return m_versionString; }

  /// Process-wide OrtEnv and CPU OrtMemoryInfo (callers must synchronize
  /// concurrent use).
  OrtEnv*        sharedEnv(QString* error = nullptr);
  OrtMemoryInfo* sharedCpuMemInfo(QString* error = nullptr);

  QString checkStatus(OrtStatus* st) const;

  /// Creates an OrtSession with the given intra-op thread count and full graph
  /// optimization.
  OrtSession* createSession(const QString& onnxPath,
                            int            intraOpThreads = 4,
                            QString*       error          = nullptr);

  /// Reads all input or output tensor names for the session.
  QString readSessionNames(const OrtSession*         sess,
                           bool                      inputs,
                           std::vector<std::string>& out) const;

  /// Queries static dimensions of input tensor `index` (-1 for dynamic
  /// dimensions).
  QVector<int64_t> sessionInputShape(const OrtSession* sess,
                                     size_t            index,
                                     QString*          error = nullptr) const;

  /// Queries runtime dimensions of an OrtValue tensor.
  QVector<int64_t> valueShape(const OrtValue* value,
                              QString*        error = nullptr) const;

  /// Reads a custom metadata entry from the ONNX model (e.g. embedded
  /// "character" dictionary).
  QString readCustomMetadata(const OrtSession* sess,
                             const char*       key,
                             QString*          error = nullptr) const;

  static QString sha256OfFile(const QString& path);
  static QString modelsRootDir();

  // Frozen ORT C API vtable pointers (slots 2..118).
  const OrtApiBase* base = nullptr;
  const OrtApi*     api  = nullptr;

  const char* (*GetErrorMessage)(const OrtStatus*)        = nullptr;
  OrtStatus* (*CreateEnv)(int, const char*, OrtEnv**)     = nullptr;
  OrtStatus* (*CreateSession)(const OrtEnv*,
                              const char*,
                              const OrtSessionOptions*,
                              OrtSession**)               = nullptr;
  OrtStatus* (*Run)(OrtSession*,
                    const OrtRunOptions*,
                    const char* const*,
                    const OrtValue* const*,
                    size_t,
                    const char* const*,
                    size_t,
                    OrtValue**)                           = nullptr;
  OrtStatus* (*CreateSessionOptions)(OrtSessionOptions**) = nullptr;
  OrtStatus* (*SetSessionGraphOptimizationLevel)(OrtSessionOptions*, int)
      = nullptr;
  OrtStatus* (*SetIntraOpNumThreads)(OrtSessionOptions*, int)     = nullptr;
  OrtStatus* (*SessionGetInputCount)(const OrtSession*, size_t*)  = nullptr;
  OrtStatus* (*SessionGetOutputCount)(const OrtSession*, size_t*) = nullptr;
  OrtStatus* (*SessionGetInputTypeInfo)(const OrtSession*,
                                        size_t,
                                        OrtTypeInfo**)            = nullptr;
  OrtStatus* (*SessionGetOutputTypeInfo)(const OrtSession*,
                                         size_t,
                                         OrtTypeInfo**)           = nullptr;
  OrtStatus* (*SessionGetInputName)(const OrtSession*,
                                    size_t,
                                    OrtAllocator*,
                                    char**)                       = nullptr;
  OrtStatus* (*SessionGetOutputName)(const OrtSession*,
                                     size_t,
                                     OrtAllocator*,
                                     char**)                      = nullptr;
  OrtStatus* (*CreateTensorWithDataAsOrtValue)(const OrtMemoryInfo*,
                                               void*,
                                               size_t,
                                               const int64_t*,
                                               size_t,
                                               int,
                                               OrtValue**)        = nullptr;
  OrtStatus* (*GetTensorMutableData)(OrtValue*, void**)           = nullptr;
  OrtStatus* (*CastTypeInfoToTensorInfo)(const OrtTypeInfo*,
                                         const OrtTensorTypeAndShapeInfo**)
      = nullptr;
  OrtStatus* (*GetDimensionsCount)(const OrtTensorTypeAndShapeInfo*, size_t*)
      = nullptr;
  OrtStatus* (*GetDimensions)(const OrtTensorTypeAndShapeInfo*,
                              int64_t*,
                              size_t)                              = nullptr;
  OrtStatus* (*GetTensorTypeAndShape)(const OrtValue*,
                                      OrtTensorTypeAndShapeInfo**) = nullptr;
  OrtStatus* (*CreateCpuMemoryInfo)(int, int, OrtMemoryInfo**)     = nullptr;
  OrtStatus* (*AllocatorFree)(OrtAllocator*, void*)                = nullptr;
  OrtStatus* (*GetAllocatorWithDefaultOptions)(OrtAllocator**)     = nullptr;
  OrtStatus* (*SessionGetModelMetadata)(const OrtSession*, OrtModelMetadata**)
      = nullptr;
  OrtStatus* (*ModelMetadataLookupCustomMetadataMap)(const OrtModelMetadata*,
                                                     OrtAllocator*,
                                                     const char*,
                                                     char**)        = nullptr;
  void (*ReleaseEnv)(OrtEnv*)                                       = nullptr;
  void (*ReleaseStatus)(OrtStatus*)                                 = nullptr;
  void (*ReleaseMemoryInfo)(OrtMemoryInfo*)                         = nullptr;
  void (*ReleaseSession)(OrtSession*)                               = nullptr;
  void (*ReleaseValue)(OrtValue*)                                   = nullptr;
  void (*ReleaseTypeInfo)(OrtTypeInfo*)                             = nullptr;
  void (*ReleaseTensorTypeAndShapeInfo)(OrtTensorTypeAndShapeInfo*) = nullptr;
  void (*ReleaseSessionOptions)(OrtSessionOptions*)                 = nullptr;
  void (*ReleaseModelMetadata)(OrtModelMetadata*)                   = nullptr;

private:
  QStringList candidateLibraryPaths() const;

  mutable QMutex m_loadMutex;
  QLibrary       m_lib;
  QString        m_libraryPath;
  QString        m_versionString;
  OrtEnv*        m_sharedEnv     = nullptr;
  OrtMemoryInfo* m_sharedMemInfo = nullptr;
};

/// Returns the process-wide ONNX Runtime loader singleton.
Runtime& runtime();

}  // namespace pinpix::ort
