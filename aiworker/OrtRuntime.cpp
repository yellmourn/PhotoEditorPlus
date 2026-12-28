#include "OrtRuntime.h"

#include "onnxruntime_c_api.h"

#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cmath>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <DirectML.h>
#else
#include <dlfcn.h>
#endif

namespace Ai {

namespace {

// The first two entries of OrtDmlApi (its own header isn't part of our copy).
struct DmlApiStart {
    OrtStatus*(ORT_API_CALL* appendDml)(OrtSessionOptions* options, int device_id);
    OrtStatus*(ORT_API_CALL* appendDmlDevice)(OrtSessionOptions* options, void* dmlDevice, void* commandQueue);
};

// Build machines have no graphics card: PEP_AI_SOFTWARE=1 uses Windows' software one, which appendDml() refuses.
bool softwareCard()
{
    static const bool on = qEnvironmentVariableIntValue("PEP_AI_SOFTWARE") > 0;
    return on;
}

#ifdef _WIN32
// A DirectML device and queue on the software card, made once and kept until the helper ends.
bool softwareDevice(const QString& engineLib, void** dmlDevice, void** commandQueue)
{
    static IDMLDevice* dml = nullptr;
    static ID3D12CommandQueue* queue = nullptr;
    if (!dml) {
        const HMODULE dxgi = LoadLibraryW(L"dxgi.dll"), d3d = LoadLibraryW(L"d3d12.dll");
        const QString mlPath = QDir::toNativeSeparators(QFileInfo(engineLib).absoluteDir().filePath("DirectML.dll"));
        const HMODULE ml = LoadLibraryW(reinterpret_cast<LPCWSTR>(mlPath.utf16()));
        if (!dxgi || !d3d || !ml)
            return false;
        const auto makeFactory = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
        const auto makeDevice = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d, "D3D12CreateDevice"));
        const auto makeDml = reinterpret_cast<HRESULT(WINAPI*)(ID3D12Device*, DML_CREATE_DEVICE_FLAGS, REFIID, void**)>(GetProcAddress(ml, "DMLCreateDevice"));
        IDXGIFactory4* factory = nullptr;
        IDXGIAdapter* adapter = nullptr;
        ID3D12Device* device = nullptr;
        D3D12_COMMAND_QUEUE_DESC desc = {};
        desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        desc.Flags = D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT;
        if (!makeFactory || !makeDevice || !makeDml || FAILED(makeFactory(IID_PPV_ARGS(&factory)))
            || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))
            || FAILED(makeDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))
            || FAILED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)))
            || FAILED(makeDml(device, DML_CREATE_DEVICE_FLAG_NONE, IID_PPV_ARGS(&dml))))
            return false;
    }
    *dmlDevice = dml;
    *commandQueue = queue;
    return true;
}
#else
bool softwareDevice(const QString&, void**, void**)
{
    return false;
}
#endif

void drop(const OrtApi* api, OrtStatus* st)
{
    if (st)
        api->ReleaseStatus(st);
}

QString takeStatus(const OrtApi* api, OrtStatus* st)
{
    if (!st)
        return QString();
    const QString msg = QString::fromUtf8(api->GetErrorMessage(st));
    api->ReleaseStatus(st);
    return msg.isEmpty() ? QString("ONNX Runtime error") : msg;
}

uint16_t toHalf(float v)
{
    uint32_t x;
    std::memcpy(&x, &v, 4);
    const uint32_t sign = (x >> 16) & 0x8000;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127 + 15;
    uint32_t mant = x & 0x7fffff;
    if (((x >> 23) & 0xff) == 0xff) // inf / nan
        return uint16_t(sign | 0x7c00 | (mant ? 0x200 : 0));
    if (exp >= 31)
        return uint16_t(sign | 0x7c00);
    if (exp <= 0) {
        if (exp < -10)
            return uint16_t(sign);
        mant |= 0x800000;
        const int shift = 14 - exp;
        uint32_t h = mant >> shift;
        if ((mant >> (shift - 1)) & 1)
            ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = sign | (uint32_t(exp) << 10) | (mant >> 13);
    if (mant & 0x1000)
        ++h; // round half up
    return uint16_t(h);
}

float fromHalf(uint16_t h)
{
    const uint32_t sign = uint32_t(h & 0x8000) << 16;
    uint32_t exp = (h >> 10) & 0x1f;
    uint32_t mant = h & 0x3ff;
    uint32_t x;
    if (exp == 0) {
        if (mant == 0) {
            x = sign;
        } else {
            exp = 127 - 15 + 1;
            while (!(mant & 0x400)) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3ff;
            x = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        x = sign | 0x7f800000 | (mant << 13);
    } else {
        x = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float v;
    std::memcpy(&v, &x, 4);
    return v;
}

std::vector<IoInfo> ioList(const OrtApi* api, OrtSession* s, bool inputs)
{
    std::vector<IoInfo> list;
    OrtAllocator* alloc = nullptr;
    drop(api, api->GetAllocatorWithDefaultOptions(&alloc));
    size_t n = 0;
    if (inputs)
        drop(api, api->SessionGetInputCount(s, &n));
    else
        drop(api, api->SessionGetOutputCount(s, &n));
    for (size_t i = 0; i < n; ++i) {
        IoInfo io;
        char* name = nullptr;
        OrtStatus* st = inputs ? api->SessionGetInputName(s, i, alloc, &name) : api->SessionGetOutputName(s, i, alloc, &name);
        if (st) {
            api->ReleaseStatus(st);
            continue;
        }
        io.name = name;
        drop(api, api->AllocatorFree(alloc, name));
        OrtTypeInfo* ti = nullptr;
        st = inputs ? api->SessionGetInputTypeInfo(s, i, &ti) : api->SessionGetOutputTypeInfo(s, i, &ti);
        if (!st && ti) {
            const OrtTensorTypeAndShapeInfo* tti = nullptr;
            if (!api->CastTypeInfoToTensorInfo(ti, &tti) && tti) {
                ONNXTensorElementDataType t;
                drop(api, api->GetTensorElementType(tti, &t));
                io.elemType = int(t);
                size_t dims = 0;
                drop(api, api->GetDimensionsCount(tti, &dims));
                io.shape.resize(dims);
                if (dims)
                    drop(api, api->GetDimensions(tti, io.shape.data(), dims));
            }
            api->ReleaseTypeInfo(ti);
        } else if (st) {
            api->ReleaseStatus(st);
        }
        list.push_back(io);
    }
    return list;
}

// DirectML misreads Reshape steps marked "allowzero" whose size has a -1 in it ("work this one out"): it fails
// with "The parameter is incorrect" or "Not enough memory". The mark only matters for sizes of 0, so it's
// switched off in a private copy of the file in memory; the file itself, which has a checksum, stays as it is.
// Returns null when the model has no such steps.
uchar* withoutAllowZero(QFile& file)
{
    static const QByteArray mark = QByteArray::fromRawData("\x0a\x09" "allowzero" "\x18\x01", 13); // name, then value 1
    if (!file.open(QIODevice::ReadOnly) || file.size() == 0)
        return nullptr;
    uchar* data = file.map(0, file.size(), QFileDevice::MapPrivateOption);
    if (!data)
        return nullptr;
    const QByteArrayView all(data, file.size());
    qsizetype found = 0;
    for (qsizetype at = all.indexOf(mark); at >= 0; at = all.indexOf(mark, at + mark.size()), ++found)
        data[at + mark.size() - 1] = 0;
    return found ? data : nullptr;
}

// The image model's graphs with stops in them (made by tools/ai/card_graphs.py), for the same weights: otherwise the whole
// model reaches the card as one job, and Windows resets a card that needs more than 2 seconds for one (error 887A0006, seen
// on an RTX 4070 Ti: the transformer at 768 pixels, the decoder at 1024). The heaviest steps are also split into pieces.
// Found by the original's checksum; empty for any other model.
QByteArray cardGraph(const QString& modelPath)
{
    QFile file(modelPath);
    if (!(modelPath.endsWith("transformer/model.onnx") || modelPath.endsWith("vae_decoder.onnx")) || !file.open(QIODevice::ReadOnly))
        return QByteArray();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    const QByteArray name = hash.result().toHex().left(12);
    QFile graph(":/graphs/" + QString::fromLatin1(name) + ".onnx");
    return graph.open(QIODevice::ReadOnly) ? graph.readAll() : QByteArray();
}

// Puts a model on the NVIDIA card. Fails when one of NVIDIA's libraries is missing.
OrtStatus* appendCuda(const OrtApi* api, OrtSessionOptions* opts, int deviceId)
{
    OrtCUDAProviderOptionsV2* cuda = nullptr;
    OrtStatus* st = api->CreateCUDAProviderOptions(&cuda);
    if (st)
        return st;
    // Memory is taken as needed instead of in blocks that double: when the card is full, Windows quietly moves
    // the rest to main memory and everything becomes many times slower.
    const std::string dev = std::to_string(deviceId);
    const char* keys[] = {"device_id", "cudnn_conv_algo_search", "arena_extend_strategy"};
    const char* vals[] = {dev.c_str(), "HEURISTIC", "kSameAsRequested"};
    st = api->UpdateCUDAProviderOptions(cuda, keys, vals, 3);
    if (!st)
        st = api->SessionOptionsAppendExecutionProvider_CUDA_V2(opts, cuda);
    api->ReleaseCUDAProviderOptions(cuda);
    return st;
}

} // namespace

Engine engineFromName(const QString& s)
{
    const QString l = s.toLower();
    if (l == "dml" || l == "directml")
        return Engine::DirectML;
    if (l == "cuda")
        return Engine::Cuda;
    if (l == "cpu")
        return Engine::Cpu;
    return Engine::Auto;
}

QString engineName(Engine e)
{
    switch (e) {
    case Engine::DirectML: return "DirectML";
    case Engine::Cuda: return "CUDA";
    case Engine::Cpu: return "CPU";
    default: return "Automatic";
    }
}

int64_t Tensor::count() const
{
    int64_t n = 1;
    for (int64_t d : shape)
        n *= d;
    return n;
}

Tensor Tensor::floats(std::vector<int64_t> s, float fill)
{
    Tensor t;
    t.shape = std::move(s);
    t.f.assign(size_t(t.count()), fill);
    return t;
}

Tensor Tensor::ints(std::vector<int64_t> s, std::vector<int64_t> values)
{
    Tensor t;
    t.type = I64;
    t.shape = std::move(s);
    t.i = std::move(values);
    t.i.resize(size_t(t.count()));
    return t;
}

Runtime::~Runtime()
{
    if (m_api && m_env)
        m_api->ReleaseEnv(m_env);
    // The library stays loaded: sessions released after this would crash otherwise.
}

bool Runtime::tryLoad(const QString& lib, Engine e, QString* why)
{
    if (!QFileInfo::exists(lib))
        return false;
#ifdef _WIN32
    // NVIDIA's libraries load each other by name while they work: Windows has to look in their folder too.
    SetDllDirectoryW(e == Engine::Cuda ? reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(QFileInfo(lib).absolutePath()).utf16()) : nullptr);
    HMODULE h = LoadLibraryExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(lib).utf16()), nullptr,
                               LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) {
        if (why)
            *why = QString("Couldn't load %1 (error %2).").arg(lib).arg(GetLastError());
        return false;
    }
    auto getBase = reinterpret_cast<const OrtApiBase*(ORT_API_CALL*)()>(GetProcAddress(h, "OrtGetApiBase"));
#else
    void* h = dlopen(lib.toLocal8Bit().constData(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        if (why)
            *why = QString("Couldn't load %1: %2").arg(lib, QString::fromLocal8Bit(dlerror()));
        return false;
    }
    auto getBase = reinterpret_cast<const OrtApiBase*(ORT_API_CALL*)()>(dlsym(h, "OrtGetApiBase"));
#endif
    if (!getBase) {
        if (why)
            *why = "The AI engine library is damaged (no OrtGetApiBase).";
        return false;
    }
    const OrtApiBase* base = getBase();
    const OrtApi* api = base->GetApi(ORT_API_VERSION);
    if (!api) {
        if (why)
            *why = QString("The AI engine is too old (%1); version 1.%2 or newer is needed.")
                       .arg(QString::fromUtf8(base->GetVersionString()))
                       .arg(ORT_API_VERSION);
        return false;
    }
    OrtEnv* env = nullptr;
    if (OrtStatus* st = api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "PhotoEditorPlus", &env)) {
        if (why)
            *why = takeStatus(api, st);
        return false;
    }
    m_lib = reinterpret_cast<void*>(h);
    m_api = api;
    m_env = env;
    m_engine = e;
    m_version = QString::fromUtf8(base->GetVersionString());
    m_libPath = lib;
    if (e == Engine::Cuda) {
        // The library itself always loads; whether NVIDIA's part and the card work shows only with a model. Without
        // this check every model would quietly run on the processor.
        const QString problem = startCuda();
        if (!problem.isEmpty()) {
            if (why)
                *why = problem;
            api->ReleaseEnv(env);
            m_lib = nullptr;
            m_api = nullptr;
            m_env = nullptr;
            m_engine = Engine::Cpu;
            m_version.clear();
            m_libPath.clear();
            return false;
        }
    }
    return true;
}

QString Runtime::startCuda() const
{
    // The smallest model there is: one step that hands on one number.
    static const QByteArray tiny = QByteArray::fromHex("08083a370a100a016112016222084964656e746974791201675a0f0a0161120a0a08080112040a0208"
                                                       "01620f0a0162120a0a08080112040a02080142040a001011");
    OrtSessionOptions* opts = nullptr;
    if (OrtStatus* st = m_api->CreateSessionOptions(&opts))
        return takeStatus(m_api, st);
    OrtSession* s = nullptr;
    OrtStatus* st = appendCuda(m_api, opts, deviceId);
    if (!st)
        st = m_api->CreateSessionFromArray(m_env, tiny.constData(), size_t(tiny.size()), opts, &s);
    m_api->ReleaseSessionOptions(opts);
    if (s)
        m_api->ReleaseSession(s);
    if (!st)
        return QString();
    const QString why = takeStatus(m_api, st);
    return why.isEmpty() ? QString("CUDA didn't start.") : why;
}

bool Runtime::load(Engine wanted, const QStringList& searchDirs, QString* why)
{
#ifdef _WIN32
    const QString libName = "onnxruntime.dll";
#else
    const QString libName = "libonnxruntime.so";
#endif
    // Each engine has its own folder: <dir>/cuda, <dir>/dml, <dir>/cpu (or the library right in <dir>).
    struct Cand { Engine e; const char* sub; };
    std::vector<Cand> order;
    switch (wanted) {
    case Engine::Cuda: order = {{Engine::Cuda, "cuda"}}; break;
    case Engine::DirectML: order = {{Engine::DirectML, "dml"}}; break;
    case Engine::Cpu: order = {{Engine::Cpu, "cpu"}, {Engine::Cpu, "dml"}, {Engine::Cpu, ""}}; break;
    default: order = {{Engine::Cuda, "cuda"}, {Engine::DirectML, "dml"}, {Engine::Cpu, "cpu"}, {Engine::Cpu, ""}}; break;
    }
    QString lastWhy;
    if (wanted == Engine::Cuda)
        m_cudaProblem = "The AI engine (CUDA) isn't installed.";
    for (const Cand& c : order)
        for (const QString& d : searchDirs) {
            const QString path = QString(c.sub).isEmpty() ? QDir(d).filePath(libName) : QDir(d).filePath(QString(c.sub) + "/" + libName);
            QString w;
            if (tryLoad(path, c.e, &w)) {
                if (c.e == Engine::Cuda)
                    m_cudaProblem.clear();
                return true;
            }
            if (c.e == Engine::Cuda && !w.isEmpty())
                m_cudaProblem = w;
            if (!w.isEmpty())
                lastWhy = w;
        }
    if (why)
        *why = lastWhy.isEmpty() ? QString("The AI engine (%1) isn't installed.").arg(engineName(wanted)) : lastWhy;
    return false;
}

std::unique_ptr<Session> Runtime::open(const QString& modelPath, QString* why, bool onProcessor)
{
    if (!m_api) {
        if (why)
            *why = "The AI engine isn't loaded.";
        return nullptr;
    }
    const OrtApi* api = m_api;
    OrtSessionOptions* opts = nullptr;
    drop(api, api->CreateSessionOptions(&opts));
    drop(api, api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL));
    if (threads > 0)
        drop(api, api->SetIntraOpNumThreads(opts, threads));
    QString epWhy;
    if (onProcessor) {
        // Every engine can also run a model on the processor.
    } else if (m_engine == Engine::DirectML) {
        const void* dml = nullptr;
        OrtStatus* st = api->GetExecutionProviderApi("DML", ORT_API_VERSION, &dml);
        if (!st && dml) {
            drop(api, api->DisableMemPattern(opts));
            drop(api, api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL));
            const auto* ep = static_cast<const DmlApiStart*>(dml);
            void *device = nullptr, *queue = nullptr;
            if (!softwareCard())
                epWhy = takeStatus(api, ep->appendDml(opts, deviceId));
            else if (softwareDevice(m_libPath, &device, &queue))
                epWhy = takeStatus(api, ep->appendDmlDevice(opts, device, queue));
            else
                epWhy = "The software graphics card couldn't be started.";
        } else {
            epWhy = st ? takeStatus(api, st) : QString("DirectML isn't available.");
        }
    } else if (m_engine == Engine::Cuda) {
        epWhy = takeStatus(api, appendCuda(api, opts, deviceId));
    }
    if (softwareCard() && !epWhy.isEmpty()) { // a check that quietly ran on the processor would prove nothing
        api->ReleaseSessionOptions(opts);
        if (why)
            *why = epWhy;
        return nullptr;
    }
    OrtSession* s = nullptr;
    OrtStatus* st = nullptr;
    // The graphics card's graphs do the big comparisons in parts, which also saves CUDA several GB of memory.
    // PEP_AI_CARD_GRAPHS=1 tries them on any engine.
    const bool forCard = !onProcessor && m_engine == Engine::DirectML;
    const bool partsFirst = forCard || (!onProcessor && m_engine == Engine::Cuda);
    const QByteArray graph = partsFirst || qEnvironmentVariableIsSet("PEP_AI_CARD_GRAPHS") ? cardGraph(modelPath) : QByteArray();
    QFile file(modelPath);
    const uchar* patched = nullptr;
    size_t bytes = 0;
    if (!graph.isEmpty()) {
        patched = reinterpret_cast<const uchar*>(graph.constData());
        bytes = size_t(graph.size());
    } else if (forCard) {
        patched = withoutAllowZero(file);
        bytes = size_t(file.size());
    }
    if (patched) {
        // Models from memory have to be told where their weights (a file of their own) are.
        st = api->AddSessionConfigEntry(opts, "session.model_external_initializers_file_folder_path",
                                        QDir::toNativeSeparators(QFileInfo(modelPath).absolutePath()).toUtf8().constData());
        if (!st)
            st = api->CreateSessionFromArray(m_env, patched, bytes, opts, &s);
    } else {
        file.close();
#ifdef _WIN32
        const std::wstring wpath = QDir::toNativeSeparators(modelPath).toStdWString();
        st = api->CreateSession(m_env, wpath.c_str(), opts, &s);
#else
        const QByteArray p = modelPath.toLocal8Bit();
        st = api->CreateSession(m_env, p.constData(), opts, &s);
#endif
    }
    api->ReleaseSessionOptions(opts);
    if (st) {
        if (why)
            *why = takeStatus(api, st) + (epWhy.isEmpty() ? QString() : "\n" + epWhy);
        return nullptr;
    }
    auto session = std::make_unique<Session>();
    session->m_api = api;
    session->m_session = s;
    session->path = modelPath;
    drop(api, api->CreateRunOptions(&session->m_runOptions));
    session->m_inputs = ioList(api, s, true);
    session->m_outputs = ioList(api, s, false);
    if (why && !epWhy.isEmpty())
        *why = epWhy; // opened, but on the processor
    return session;
}

Session::~Session()
{
    if (m_runOptions)
        m_api->ReleaseRunOptions(m_runOptions);
    if (m_session)
        m_api->ReleaseSession(m_session);
}

void Session::cancel()
{
    m_cancelled = true;
    if (m_runOptions)
        drop(m_api, m_api->RunOptionsSetTerminate(m_runOptions));
}

void Session::resetCancel()
{
    m_cancelled = false;
    if (m_runOptions)
        drop(m_api, m_api->RunOptionsUnsetTerminate(m_runOptions));
}

bool Session::run(const std::map<std::string, Tensor>& in, std::vector<Tensor>& out, QString* why,
                  const std::vector<std::string>& wanted)
{
    const OrtApi* api = m_api;
    OrtMemoryInfo* mem = nullptr;
    drop(api, api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem));
    std::vector<const char*> inNames;
    std::vector<OrtValue*> inVals;
    // Converted buffers must live until Run returns.
    std::vector<std::vector<uint16_t>> halfBufs;
    std::vector<std::vector<int32_t>> i32Bufs;
    std::vector<std::vector<uint8_t>> u8Bufs;
    std::vector<std::vector<int64_t>> i64Bufs;
    std::vector<std::vector<float>> f32Bufs;
    halfBufs.reserve(in.size());
    i32Bufs.reserve(in.size());
    u8Bufs.reserve(in.size());
    i64Bufs.reserve(in.size());
    f32Bufs.reserve(in.size());
    QString err;
    auto cleanup = [&] {
        for (OrtValue* v : inVals)
            api->ReleaseValue(v);
        api->ReleaseMemoryInfo(mem);
    };
    for (const IoInfo& io : m_inputs) {
        auto it = in.find(io.name);
        if (it == in.end()) {
            err = QString("The model needs an input called %1.").arg(QString::fromStdString(io.name));
            break;
        }
        const Tensor& t = it->second;
        void* data = nullptr;
        size_t bytes = 0;
        const auto type = ONNXTensorElementDataType(io.elemType);
        const size_t n = size_t(t.count());
        switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            halfBufs.emplace_back(n);
            auto& b = halfBufs.back();
            for (size_t k = 0; k < n; ++k)
                b[k] = toHalf(t.type == Tensor::F32 || t.type == Tensor::F16 ? t.f[k] : float(t.i[k]));
            data = b.data();
            bytes = n * 2;
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
            i64Bufs.emplace_back(n);
            auto& b = i64Bufs.back();
            for (size_t k = 0; k < n; ++k)
                b[k] = t.type == Tensor::F32 ? int64_t(std::lround(t.f[k])) : t.i[k];
            data = b.data();
            bytes = n * 8;
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
            i32Bufs.emplace_back(n);
            auto& b = i32Bufs.back();
            for (size_t k = 0; k < n; ++k)
                b[k] = int32_t(t.type == Tensor::F32 ? std::lround(t.f[k]) : t.i[k]);
            data = b.data();
            bytes = n * 4;
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
            u8Bufs.emplace_back(n);
            auto& b = u8Bufs.back();
            for (size_t k = 0; k < n; ++k)
                b[k] = uint8_t(t.type == Tensor::F32 ? std::lround(t.f[k]) : t.i[k]);
            data = b.data();
            bytes = n;
            break;
        }
        default: {
            if (t.type == Tensor::F32 || t.type == Tensor::F16) {
                data = const_cast<float*>(t.f.data());
            } else {
                f32Bufs.emplace_back(n);
                for (size_t k = 0; k < n; ++k)
                    f32Bufs.back()[k] = float(t.i[k]);
                data = f32Bufs.back().data();
            }
            bytes = n * 4;
            break;
        }
        }
        static int64_t emptyData[1] = {0};
        if (bytes == 0 || !data)
            data = emptyData; // an empty tensor (e.g. no boxes) still needs a valid pointer
        OrtValue* v = nullptr;
        if (OrtStatus* st = api->CreateTensorWithDataAsOrtValue(mem, data, bytes, t.shape.data(), t.shape.size(), type, &v)) {
            err = takeStatus(api, st);
            break;
        }
        inNames.push_back(io.name.c_str());
        inVals.push_back(v);
    }
    if (!err.isEmpty()) {
        cleanup();
        if (why)
            *why = err;
        return false;
    }
    std::vector<const char*> outNames;
    if (wanted.empty()) {
        for (const IoInfo& io : m_outputs)
            outNames.push_back(io.name.c_str());
    } else {
        for (const std::string& w : wanted)
            outNames.push_back(w.c_str());
    }
    std::vector<OrtValue*> outVals(outNames.size(), nullptr);
    OrtStatus* st = api->Run(m_session, m_runOptions, inNames.data(), inVals.data(), inVals.size(), outNames.data(),
                             outNames.size(), outVals.data());
    cleanup();
    if (st) {
        if (why)
            *why = m_cancelled ? QString("Cancelled.") : takeStatus(api, st);
        else
            api->ReleaseStatus(st);
        for (OrtValue* v : outVals)
            if (v)
                api->ReleaseValue(v);
        return false;
    }
    out.clear();
    for (OrtValue* v : outVals) {
        Tensor t;
        OrtTensorTypeAndShapeInfo* info = nullptr;
        drop(api, api->GetTensorTypeAndShape(v, &info));
        size_t dims = 0;
        drop(api, api->GetDimensionsCount(info, &dims));
        t.shape.resize(dims);
        if (dims)
            drop(api, api->GetDimensions(info, t.shape.data(), dims));
        ONNXTensorElementDataType type;
        drop(api, api->GetTensorElementType(info, &type));
        api->ReleaseTensorTypeAndShapeInfo(info);
        void* data = nullptr;
        drop(api, api->GetTensorMutableData(v, &data));
        const size_t n = size_t(t.count());
        switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            t.f.assign(static_cast<float*>(data), static_cast<float*>(data) + n);
            break;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            t.f.resize(n);
            const uint16_t* h = static_cast<const uint16_t*>(data);
            for (size_t k = 0; k < n; ++k)
                t.f[k] = fromHalf(h[k]);
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: {
            t.f.resize(n);
            for (size_t k = 0; k < n; ++k)
                t.f[k] = float(static_cast<const double*>(data)[k]);
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
            t.f.resize(n);
            for (size_t k = 0; k < n; ++k)
                t.f[k] = float(static_cast<const uint8_t*>(data)[k]);
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
            t.f.resize(n);
            for (size_t k = 0; k < n; ++k)
                t.f[k] = float(static_cast<const int32_t*>(data)[k]);
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
            t.type = Tensor::I64;
            t.i.assign(static_cast<int64_t*>(data), static_cast<int64_t*>(data) + n);
            break;
        }
        default:
            break;
        }
        api->ReleaseValue(v);
        out.push_back(std::move(t));
    }
    return true;
}

} // namespace Ai
