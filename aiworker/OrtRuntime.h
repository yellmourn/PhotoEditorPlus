// Thin wrapper over the ONNX Runtime C API. onnxruntime.dll / libonnxruntime.so is loaded at run time
// from an engine folder, so the worker (and never the editor) depends on it only when AI is used.
#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct OrtApi;
struct OrtEnv;
struct OrtSession;
struct OrtRunOptions;

namespace Ai {

enum class Engine { Auto, DirectML, Cuda, Cpu };
Engine engineFromName(const QString& s);
QString engineName(Engine e);

// A dense tensor in host memory. Float32 is the working type; float16/int64/int32/uint8/bool are
// converted at the session boundary as the model asks.
struct Tensor {
    enum Type { F32, F16, I64, I32, U8, Bool };
    std::vector<int64_t> shape;
    std::vector<float> f;      // F32 data (also used when the model wants F16)
    std::vector<int64_t> i;    // I64 / I32 / Bool / U8 data
    Type type = F32;
    int64_t count() const;
    static Tensor floats(std::vector<int64_t> shape, float fill = 0.f);
    static Tensor ints(std::vector<int64_t> shape, std::vector<int64_t> values);
    float& at4(int64_t n, int64_t c, int64_t y, int64_t x) { return f[((n * shape[1] + c) * shape[2] + y) * shape[3] + x]; }
    float at4(int64_t n, int64_t c, int64_t y, int64_t x) const { return f[((n * shape[1] + c) * shape[2] + y) * shape[3] + x]; }
};

struct IoInfo {
    std::string name;
    std::vector<int64_t> shape; // -1 = dynamic
    int elemType = 1;           // ONNXTensorElementDataType
};

class Session;

class Runtime {
public:
    // Loads ONNX Runtime from the first engine folder that works. Returns false with a reason.
    bool load(Engine wanted, const QStringList& searchDirs, QString* why);
    bool loaded() const { return m_api != nullptr; }
    Engine engine() const { return m_engine; }
    QString runtimeVersion() const { return m_version; }
    QString libraryPath() const { return m_libPath; }
    QString cudaProblem() const { return m_cudaProblem; } // CUDA was wanted but can't start here: why (another engine is used)
    int deviceId = 0;
    int threads = 0;

    std::unique_ptr<Session> open(const QString& modelPath, QString* why, bool onProcessor = false);
    const OrtApi* api() const { return m_api; }
    OrtEnv* env() const { return m_env; }

    ~Runtime();

private:
    bool tryLoad(const QString& lib, Engine e, QString* why);
    QString startCuda() const; // empty = it works
    void* m_lib = nullptr;
    const OrtApi* m_api = nullptr;
    OrtEnv* m_env = nullptr;
    Engine m_engine = Engine::Cpu;
    QString m_version, m_libPath, m_cudaProblem;
};

class Session {
public:
    ~Session();
    const std::vector<IoInfo>& inputs() const { return m_inputs; }
    const std::vector<IoInfo>& outputs() const { return m_outputs; }
    // Runs with the given named inputs; returns the outputs (as F32 or I64) in model order.
    bool run(const std::map<std::string, Tensor>& in, std::vector<Tensor>& out, QString* why,
             const std::vector<std::string>& wanted = {});
    // Stops a run in progress (from another thread).
    void cancel();
    bool cancelled() const { return m_cancelled; }
    void resetCancel();
    QString path;

private:
    friend class Runtime;
    const OrtApi* m_api = nullptr;
    OrtSession* m_session = nullptr;
    OrtRunOptions* m_runOptions = nullptr;
    std::vector<IoInfo> m_inputs, m_outputs;
    volatile bool m_cancelled = false;
};

} // namespace Ai
