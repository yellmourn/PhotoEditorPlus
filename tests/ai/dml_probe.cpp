// Runs one ONNX model through ONNX Runtime + DirectML on Windows' software graphics card (WARP), which
// the normal DirectML set-up refuses. usage: dml_probe <model> <inputs.txt> <out.bin> <all|basic|none> [name=size...]
// inputs.txt: one line per input: name type(1 float, 7 int64, 10 half) file dims...
#include "onnxruntime_c_api.h"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <DirectML.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>
struct DmlApi {
    OrtStatus*(ORT_API_CALL* append)(OrtSessionOptions*, int);
    OrtStatus*(ORT_API_CALL* append1)(OrtSessionOptions*, IDMLDevice*, ID3D12CommandQueue*);
};
static const OrtApi* A;
static void ck(OrtStatus* s, const char* w) { if (s) { printf("FAILED %s: %s\n", w, A->GetErrorMessage(s)); fflush(stdout); _exit(1); } }
static void hr(HRESULT h, const char* w) { if (FAILED(h)) { printf("FAILED %s: %08lx\n", w, (unsigned long)h); fflush(stdout); _exit(1); } }
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int main(int c, char** v)
{
    A = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    OrtEnv* env; ck(A->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "p", &env), "env");
    OrtSessionOptions* o; ck(A->CreateSessionOptions(&o), "opts");
    const std::string lvl = v[4];
    ck(A->SetSessionGraphOptimizationLevel(o, lvl == "none" ? ORT_DISABLE_ALL : lvl == "basic" ? ORT_ENABLE_BASIC : ORT_ENABLE_ALL), "level");
    ck(A->DisableMemPattern(o), "mem"); ck(A->SetSessionExecutionMode(o, ORT_SEQUENTIAL), "seq");
    for (int i = 5; i < c; ++i) {
        std::string s = v[i]; const size_t e = s.find('=');
        ck(A->AddFreeDimensionOverrideByName(o, s.substr(0, e).c_str(), atoll(s.c_str() + e + 1)), "dim");
    }
    IDXGIFactory4* f; hr(CreateDXGIFactory1(IID_PPV_ARGS(&f)), "factory");
    IDXGIAdapter* ad; hr(f->EnumWarpAdapter(IID_PPV_ARGS(&ad)), "warp");
    ID3D12Device* d; hr(D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d)), "device");
    D3D12_FEATURE_DATA_D3D12_OPTIONS4 o4{}; d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &o4, sizeof o4);
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; qd.Flags = D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT;
    ID3D12CommandQueue* q; hr(d->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)), "queue");
    IDMLDevice* dml; hr(DMLCreateDevice(d, DML_CREATE_DEVICE_FLAG_NONE, IID_PPV_ARGS(&dml)), "dml");
    const void* api; ck(A->GetExecutionProviderApi("DML", ORT_API_VERSION, &api), "api");
    ck(static_cast<const DmlApi*>(api)->append1(o, dml, q), "append");
    double t = now();
    OrtSession* s; std::wstring m(v[1], v[1] + strlen(v[1])); ck(A->CreateSession(env, m.c_str(), o, &s), "open");
    printf("half=%d opened %.1fs", o4.Native16BitShaderOpsSupported, now() - t); fflush(stdout);
    OrtMemoryInfo* mem; ck(A->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem), "mi");
    std::vector<std::string> names; std::vector<std::vector<char>> bufs; std::vector<OrtValue*> vals;
    std::ifstream in(v[2]); std::string line;
    while (std::getline(in, line)) {
        std::istringstream l(line); std::string n, file; int type; l >> n >> type >> file;
        std::vector<int64_t> dims; int64_t x; while (l >> x) dims.push_back(x);
        std::ifstream b(file, std::ios::binary);
        bufs.emplace_back(std::istreambuf_iterator<char>(b), std::istreambuf_iterator<char>());
        OrtValue* val = nullptr;
        ck(A->CreateTensorWithDataAsOrtValue(mem, bufs.back().data(), bufs.back().size(), dims.data(), dims.size(), ONNXTensorElementDataType(type), &val), "input");
        names.push_back(n); vals.push_back(val);
    }
    std::vector<const char*> np; for (auto& n : names) np.push_back(n.c_str());
    OrtAllocator* al; ck(A->GetAllocatorWithDefaultOptions(&al), "al");
    char* on; ck(A->SessionGetOutputName(s, 0, al, &on), "on");
    for (int k = 0; k < 2; ++k) {
        t = now(); OrtValue* out = nullptr;
        ck(A->Run(s, nullptr, np.data(), vals.data(), vals.size(), &on, 1, &out), "run");
        printf(", run %.1fs", now() - t); fflush(stdout);
        OrtTensorTypeAndShapeInfo* ti; ck(A->GetTensorTypeAndShape(out, &ti), "ti");
        size_t n; ck(A->GetTensorShapeElementCount(ti, &n), "n"); ONNXTensorElementDataType ty; ck(A->GetTensorElementType(ti, &ty), "ty");
        void* p; ck(A->GetTensorMutableData(out, &p), "data");
        std::ofstream(v[3], std::ios::binary).write(static_cast<char*>(p), std::streamsize(n * (ty == 1 ? 4 : 2)));
        A->ReleaseValue(out);
    }
    printf(", ok\n"); fflush(stdout); _exit(0);
}
