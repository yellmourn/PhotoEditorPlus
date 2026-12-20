// pep8bf: runs Photoshop-compatible .8bf filter plug-ins for PhotoEditorPlus.
//
// It is a separate little program on purpose: a plug-in that crashes only takes this helper
// down, never the editor. The editor talks to it through files:
//
//   pep8bf list <out.json> <folder> [<folder>...]
//       Writes one JSON object per line: {"file","entry","category","name"}
//   pep8bf run <plugin.8bf> <entry> <image.bin> <params.bin> <showDialog 0|1> <fgRRGGBB> <bgRRGGBB>
//       image.bin: int32 width, int32 height, then width*height*3 bytes RGB (rows top to bottom).
//       The filtered image is written back to image.bin. params.bin holds the plug-in's saved
//       settings (read before, written after). Exit code 0 = done, 1 = cancelled, 2 = error
//       (message in image.bin.err).
//
// The structures below follow the public layout of the plug-in interface (pack 4).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#pragma pack(push, 4)

typedef unsigned char PSBoolean;
typedef int16_t OSErr;
typedef int32_t Fixed;
typedef void* PIHandle;
typedef void* BufferID;
typedef uint32_t ResType;

struct Point16 { int16_t v, h; };
struct Rect16 { int16_t top, left, bottom, right; };
struct VRect { int32_t top, left, bottom, right; };
struct RGBColor16 { uint16_t red, green, blue; };
struct PlugInMonitor { Fixed gamma, redX, redY, greenX, greenY, blueX, blueY, whiteX, whiteY, ambient; };
struct PlatformData { intptr_t hwnd; };

typedef PSBoolean (*TestAbortProc)();
typedef void (*ProgressProc)(int32_t done, int32_t total);
typedef OSErr (*AdvanceStateProc)();
typedef void (*ProcessEventProc)(void* event);
typedef OSErr (*ColorServicesProc)(void* info);
typedef OSErr (*GetPropertyProc)(uint32_t signature, uint32_t key, int32_t index, intptr_t* simpleProperty, PIHandle* complexProperty);
typedef OSErr (*SetPropertyProc)(uint32_t signature, uint32_t key, int32_t index, intptr_t simpleProperty, PIHandle complexProperty);

struct PSPixelMap {
    int32_t version;
    VRect bounds;
    int32_t imageMode;
    int32_t rowBytes;
    int32_t colBytes;
    int32_t planeBytes;
    void* baseAddr;
};
typedef OSErr (*DisplayPixelsProc)(const PSPixelMap* source, const VRect* srcRect, int32_t dstRow, int32_t dstCol, void* platformContext);

struct BufferProcs {
    int16_t bufferProcsVersion;
    int16_t numBufferProcs;
    OSErr (*allocateProc)(int32_t size, BufferID* bufferID);
    void* (*lockProc)(BufferID bufferID, PSBoolean moveHigh);
    void (*unlockProc)(BufferID bufferID);
    void (*freeProc)(BufferID bufferID);
    int32_t (*spaceProc)();
};

struct HandleProcs {
    int16_t handleProcsVersion;
    int16_t numHandleProcs;
    PIHandle (*newProc)(int32_t size);
    void (*disposeProc)(PIHandle h);
    int32_t (*getSizeProc)(PIHandle h);
    OSErr (*setSizeProc)(PIHandle h, int32_t newSize);
    void* (*lockProc)(PIHandle h, PSBoolean moveHigh);
    void (*unlockProc)(PIHandle h);
    void (*recoverSpaceProc)(int32_t size);
    void (*disposeRegularHandleProc)(PIHandle h);
};

struct ResourceProcs {
    int16_t resourceProcsVersion;
    int16_t numResourceProcs;
    int16_t (*countProc)(ResType type);
    PIHandle (*getProc)(ResType type, int16_t index);
    void (*deleteProc)(ResType type, int16_t index);
    OSErr (*addProc)(ResType type, PIHandle data);
};

struct PropertyProcs {
    int16_t propertyProcsVersion;
    int16_t numPropertyProcs;
    GetPropertyProc getPropertyProc;
    SetPropertyProc setPropertyProc;
};

struct FilterRecord {
    int32_t serial;
    TestAbortProc abortProc;
    ProgressProc progressProc;
    PIHandle parameters;
    Point16 imageSize;
    int16_t planes;
    Rect16 filterRect;
    RGBColor16 background;
    RGBColor16 foreground;
    int32_t maxSpace;
    int32_t bufferSpace;
    Rect16 inRect;
    int16_t inLoPlane;
    int16_t inHiPlane;
    Rect16 outRect;
    int16_t outLoPlane;
    int16_t outHiPlane;
    void* inData;
    int32_t inRowBytes;
    void* outData;
    int32_t outRowBytes;
    PSBoolean isFloating;
    PSBoolean haveMask;
    PSBoolean autoMask;
    Rect16 maskRect;
    void* maskData;
    int32_t maskRowBytes;
    unsigned char backColor[4];
    unsigned char foreColor[4];
    uint32_t hostSig;
    void* hostProcs;
    int16_t imageMode;
    Fixed imageHRes;
    Fixed imageVRes;
    Point16 floatCoord;
    Point16 wholeSize;
    PlugInMonitor monitor;
    PlatformData* platformData;
    BufferProcs* bufferProcs;
    ResourceProcs* resourceProcs;
    ProcessEventProc processEvent;
    DisplayPixelsProc displayPixels;
    HandleProcs* handleProcs;
    PSBoolean supportsDummyChannels;
    PSBoolean supportsAlternateLayouts;
    int16_t wantLayout;
    int16_t filterCase;
    int16_t dummyPlaneValue;
    void* premiereHook;
    AdvanceStateProc advanceState;
    PSBoolean supportsAbsolute;
    PSBoolean wantsAbsolute;
    GetPropertyProc getPropertyObsolete;
    PSBoolean cannotUndo;
    PSBoolean supportsPadding;
    int16_t inputPadding;
    int16_t outputPadding;
    int16_t maskPadding;
    unsigned char samplingSupport;
    unsigned char reservedByte;
    Fixed inputRate;
    Fixed maskRate;
    ColorServicesProc colorServices;
    int16_t inLayerPlanes, inTransparencyMask, inLayerMasks, inInvertedLayerMasks, inNonLayerPlanes;
    int16_t outLayerPlanes, outTransparencyMask, outLayerMasks, outInvertedLayerMasks, outNonLayerPlanes;
    int16_t absLayerPlanes, absTransparencyMask, absLayerMasks, absInvertedLayerMasks, absNonLayerPlanes;
    int16_t inPreDummyPlanes, inPostDummyPlanes, outPreDummyPlanes, outPostDummyPlanes;
    int32_t inColumnBytes, inPlaneBytes, outColumnBytes, outPlaneBytes;
    void* imageServicesProcs;
    PropertyProcs* propertyProcs;
    int16_t inTileHeight, inTileWidth;
    Point16 inTileOrigin;
    int16_t absTileHeight, absTileWidth;
    Point16 absTileOrigin;
    int16_t outTileHeight, outTileWidth;
    Point16 outTileOrigin;
    int16_t maskTileHeight, maskTileWidth;
    Point16 maskTileOrigin;
    void* descriptorParameters;
    void* errorString;
    void* channelPortProcs;
    void* documentInfo;
    void* sSPBasic;
    void* plugInRef;
    int32_t depth;
    PIHandle iccProfileData;
    int32_t iccProfileSize;
    int32_t canUseICCProfiles;
    unsigned char reserved[54];
};

#pragma pack(pop)

typedef void (*PluginEntry)(int16_t selector, FilterRecord* record, intptr_t* data, int16_t* result);

namespace {

constexpr int16_t kSelAbout = 0, kSelParameters = 1, kSelPrepare = 2, kSelStart = 3, kSelContinue = 4, kSelFinish = 5;
constexpr OSErr noErr = 0, userCanceledErr = -128, memFullErr = -108, errPlugInPropertyUndefined = -30901, paramErr = -50;

// ---------------------------------------------------------------- image state
int g_w = 0, g_h = 0;
std::vector<unsigned char> g_img;   // RGB, the working image (output is written here)
std::vector<unsigned char> g_src;   // RGB, the untouched input
FilterRecord g_rec;
std::vector<unsigned char> g_inBuf, g_outBuf;
Rect16 g_lastOutRect{0, 0, 0, 0};
int16_t g_lastOutLo = 0, g_lastOutHi = -1;
int32_t g_lastOutRowBytes = 0;
PlatformData g_platform{0};

bool rectEmpty(const Rect16& r) { return r.right <= r.left || r.bottom <= r.top; }

void storeOutput()
{
    if (rectEmpty(g_lastOutRect) || g_outBuf.empty() || g_lastOutHi < g_lastOutLo)
        return;
    const int nplanes = g_lastOutHi - g_lastOutLo + 1;
    for (int y = g_lastOutRect.top; y < g_lastOutRect.bottom; ++y) {
        if (y < 0 || y >= g_h)
            continue;
        const unsigned char* row = g_outBuf.data() + size_t(y - g_lastOutRect.top) * g_lastOutRowBytes;
        for (int x = g_lastOutRect.left; x < g_lastOutRect.right; ++x) {
            if (x < 0 || x >= g_w)
                continue;
            for (int p = 0; p < nplanes; ++p) {
                const int plane = g_lastOutLo + p;
                if (plane < 3)
                    g_img[(size_t(y) * g_w + x) * 3 + plane] = row[size_t(x - g_lastOutRect.left) * nplanes + p];
            }
        }
    }
}

void fill(std::vector<unsigned char>& buf, const std::vector<unsigned char>& from, const Rect16& r, int lo, int hi, int32_t& rowBytes, int padding)
{
    const int nplanes = hi - lo + 1;
    const int w = r.right - r.left, h = r.bottom - r.top;
    rowBytes = w * nplanes;
    buf.assign(size_t(rowBytes) * h + 16, 0);
    for (int y = 0; y < h; ++y) {
        const int sy = r.top + y;
        for (int x = 0; x < w; ++x) {
            const int sx = r.left + x;
            for (int p = 0; p < nplanes; ++p) {
                const int plane = lo + p;
                unsigned char v = 0;
                if (sx >= 0 && sy >= 0 && sx < g_w && sy < g_h && plane < 3)
                    v = from[(size_t(sy) * g_w + sx) * 3 + plane];
                else if (padding >= 0 && plane < 3) {
                    // Edge pixels repeated (padding "edge") or a fixed value.
                    const int cx = sx < 0 ? 0 : (sx >= g_w ? g_w - 1 : sx), cy = sy < 0 ? 0 : (sy >= g_h ? g_h - 1 : sy);
                    v = padding == 0x7FFF ? from[(size_t(cy) * g_w + cx) * 3 + plane] : (unsigned char)padding;
                } else if (plane >= 3)
                    v = 255;
                buf[size_t(y) * rowBytes + size_t(x) * nplanes + p] = v;
            }
        }
    }
}

OSErr advanceState()
{
    storeOutput();
    FilterRecord& r = g_rec;
    if (!rectEmpty(r.inRect) && r.inHiPlane >= r.inLoPlane) {
        fill(g_inBuf, g_src, r.inRect, r.inLoPlane, r.inHiPlane, r.inRowBytes, r.inputPadding == -1 ? 0x7FFF : r.inputPadding);
        r.inData = g_inBuf.data();
        r.inColumnBytes = r.inHiPlane - r.inLoPlane + 1;
        r.inPlaneBytes = 1;
    } else
        r.inData = nullptr;
    if (!rectEmpty(r.outRect) && r.outHiPlane >= r.outLoPlane) {
        fill(g_outBuf, g_img, r.outRect, r.outLoPlane, r.outHiPlane, r.outRowBytes, 0x7FFF);
        r.outData = g_outBuf.data();
        r.outColumnBytes = r.outHiPlane - r.outLoPlane + 1;
        r.outPlaneBytes = 1;
        g_lastOutRect = r.outRect;
        g_lastOutLo = r.outLoPlane;
        g_lastOutHi = r.outHiPlane;
        g_lastOutRowBytes = r.outRowBytes;
    } else {
        r.outData = nullptr;
        g_lastOutRect = Rect16{0, 0, 0, 0};
    }
    r.maskData = nullptr;
    return noErr;
}

PSBoolean testAbort()
{
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return 0;
}
void progress(int32_t, int32_t) {}
void processEvent(void*) {}
OSErr colorServices(void*) { return paramErr; }

OSErr displayPixels(const PSPixelMap* src, const VRect* srcRect, int32_t dstRow, int32_t dstCol, void* ctx)
{
    if (!src || !srcRect || !ctx)
        return paramErr;
    const int w = srcRect->right - srcRect->left, h = srcRect->bottom - srcRect->top;
    if (w <= 0 || h <= 0)
        return noErr;
    std::vector<uint32_t> dib(size_t(w) * h);
    const unsigned char* base = static_cast<const unsigned char*>(src->baseAddr);
    const bool gray = src->imageMode == 1 || src->imageMode == 2 || src->imageMode == 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const unsigned char* p = base + size_t(srcRect->top - src->bounds.top + y) * src->rowBytes
                                     + size_t(srcRect->left - src->bounds.left + x) * src->colBytes;
            unsigned char r, g, b;
            if (gray)
                r = g = b = p[0];
            else {
                r = p[0];
                g = p[src->planeBytes];
                b = p[2 * src->planeBytes];
            }
            dib[size_t(y) * w + x] = (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
        }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(static_cast<HDC>(ctx), dstCol, dstRow, DWORD(w), DWORD(h), 0, 0, 0, UINT(h), dib.data(), &bi, DIB_RGB_COLORS);
    return noErr;
}

// ---------------------------------------------------------------- handles and buffers (Windows global memory)
PIHandle newHandle(int32_t size) { return GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, SIZE_T(size > 0 ? size : 0)); }
void disposeHandle(PIHandle h) { if (h) GlobalFree(h); }
int32_t handleSize(PIHandle h) { return h ? int32_t(GlobalSize(h)) : 0; }
OSErr setHandleSize(PIHandle h, int32_t size)
{
    if (!h)
        return paramErr;
    return GlobalReAlloc(h, SIZE_T(size), GMEM_MOVEABLE | GMEM_ZEROINIT) == h ? noErr : memFullErr;
}
void* lockHandle(PIHandle h, PSBoolean) { return h ? GlobalLock(h) : nullptr; }
void unlockHandle(PIHandle h) { if (h) GlobalUnlock(h); }
void recoverSpace(int32_t) {}

OSErr allocBuffer(int32_t size, BufferID* id)
{
    *id = std::malloc(size_t(size > 0 ? size : 1));
    return *id ? noErr : memFullErr;
}
void* lockBuffer(BufferID id, PSBoolean) { return id; }
void unlockBuffer(BufferID) {}
void freeBuffer(BufferID id) { std::free(id); }
int32_t bufferSpace() { return 1 << 30; }

int16_t countResources(ResType) { return 0; }
PIHandle getResource(ResType, int16_t) { return nullptr; }
void deleteResource(ResType, int16_t) {}
OSErr addResource(ResType, PIHandle) { return noErr; }

OSErr getProperty(uint32_t, uint32_t key, int32_t, intptr_t* simple, PIHandle*)
{
    switch (key) {
    case 0x6E756368: // 'nuch' number of channels
        if (simple) *simple = 3;
        return noErr;
    case 0x696E7472: // 'intr' interpolation method
        if (simple) *simple = 2;
        return noErr;
    case 0x6E756d6C: // 'numl' number of layers
        if (simple) *simple = 1;
        return noErr;
    default:
        return errPlugInPropertyUndefined;
    }
}
OSErr setProperty(uint32_t, uint32_t, int32_t, intptr_t, PIHandle) { return errPlugInPropertyUndefined; }

BufferProcs g_bufferProcs{2, 5, allocBuffer, lockBuffer, unlockBuffer, freeBuffer, bufferSpace};
HandleProcs g_handleProcs{1, 8, newHandle, disposeHandle, handleSize, setHandleSize, lockHandle, unlockHandle, recoverSpace, disposeHandle};
ResourceProcs g_resourceProcs{3, 4, countResources, getResource, deleteResource, addResource};
PropertyProcs g_propertyProcs{1, 2, getProperty, setProperty};

// ---------------------------------------------------------------- PiPL reading
std::string pstr(const unsigned char* p, size_t max)
{
    if (max == 0)
        return {};
    size_t n = p[0];
    if (n + 1 > max)
        n = max - 1;
    return std::string(reinterpret_cast<const char*>(p + 1), n);
}

std::string jsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

// Converts the plug-in's ANSI text (names, categories) to UTF-8.
std::string toUtf8(const std::string& ansi)
{
    if (ansi.empty())
        return ansi;
    const int wn = MultiByteToWideChar(CP_ACP, 0, ansi.data(), int(ansi.size()), nullptr, 0);
    std::wstring w(size_t(wn), L'\0');
    MultiByteToWideChar(CP_ACP, 0, ansi.data(), int(ansi.size()), &w[0], wn);
    const int un = WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, nullptr, 0, nullptr, nullptr);
    std::string u(size_t(un), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, &u[0], un, nullptr, nullptr);
    return u;
}

struct Found { std::string entry, category, name; bool filter = false; };
std::vector<Found> g_found;

BOOL CALLBACK enumPipl(HMODULE mod, LPCWSTR type, LPWSTR name, LONG_PTR)
{
    HRSRC res = FindResourceW(mod, name, type);
    if (!res)
        return TRUE;
    HGLOBAL h = LoadResource(mod, res);
    const DWORD size = SizeofResource(mod, res);
    const unsigned char* p = static_cast<const unsigned char*>(LockResource(h));
    if (!p || size < 10)
        return TRUE;
    size_t off = 2; // int16 resource version
    auto rd32 = [&](int32_t& v) {
        if (off + 4 > size) return false;
        std::memcpy(&v, p + off, 4);
        off += 4;
        return true;
    };
    int32_t version = 0, count = 0;
    if (!rd32(version) || !rd32(count))
        return TRUE;
    Found f;
    for (int i = 0; i < count; ++i) {
        int32_t vendor, key, id, len;
        if (!rd32(vendor) || !rd32(key) || !rd32(id) || !rd32(len) || len < 0 || off + size_t(len) > size)
            break;
        const unsigned char* d = p + off;
        switch (uint32_t(key)) {
        case 0x6B696E64: // 'kind'
            f.filter = std::memcmp(d, "MFB8", 4) == 0 || std::memcmp(d, "8BFM", 4) == 0;
            break;
        case 0x38363634: // '8664' x64 entry point
            f.entry = std::string(reinterpret_cast<const char*>(d), strnlen(reinterpret_cast<const char*>(d), size_t(len)));
            break;
        case 0x63617467: // 'catg'
            f.category = toUtf8(pstr(d, size_t(len)));
            break;
        case 0x6E616D65: // 'name'
            f.name = toUtf8(pstr(d, size_t(len)));
            break;
        default:
            break;
        }
        off += size_t((len + 3) & ~3);
    }
    if (f.filter && !f.entry.empty())
        g_found.push_back(f);
    return TRUE;
}

std::wstring widen(const char* s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1)
        MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

std::string narrow(const std::wstring& w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
    if (n > 1)
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

void listFolder(const std::wstring& dir, FILE* out, int depth)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..")
            continue;
        const std::wstring path = dir + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 4)
                listFolder(path, out, depth + 1);
            continue;
        }
        if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".8bf") != 0)
            continue;
        HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (!mod)
            continue;
        g_found.clear();
        EnumResourceNamesW(mod, L"PIPL", enumPipl, 0);
        FreeLibrary(mod);
        for (const Found& f : g_found)
            std::fprintf(out, "{\"file\":\"%s\",\"entry\":\"%s\",\"category\":\"%s\",\"name\":\"%s\"}\n", jsonEscape(narrow(path)).c_str(),
                         jsonEscape(f.entry).c_str(), jsonEscape(f.category).c_str(), jsonEscape(f.name).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool readFile(const std::wstring& path, std::vector<unsigned char>& data)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f)
        return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    data.resize(size_t(n > 0 ? n : 0));
    const bool ok = n <= 0 || std::fread(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    return ok;
}

bool writeFile(const std::wstring& path, const void* data, size_t n)
{
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f)
        return false;
    const bool ok = n == 0 || std::fwrite(data, 1, n, f) == n;
    std::fclose(f);
    return ok;
}

void fail(const std::wstring& imagePath, const std::string& msg)
{
    writeFile(imagePath + L".err", msg.data(), msg.size());
}

unsigned hexColor(const char* s) { return unsigned(std::strtoul(s, nullptr, 16)); }

// Plain-language meaning of a plug-in result code (Photoshop SDK error numbers).
std::string explain(int16_t code)
{
    switch (code) {
    case -30100: return "it didn't accept its settings";
    case -30101: return "it doesn't work on this kind of image (colour mode or bit depth)";
    case -30900: return "it needs something from the host program that PhotoEditorPlus doesn't offer yet";
    case -30901: case -30902: case -30903: return "it asked for a host feature PhotoEditorPlus doesn't offer yet";
    case -108: case -109: case -117: return "it ran out of memory";
    case -34: return "the disk is full";
    case -19: case -20: case -23: case -36: case -39: return "it couldn't read or write one of its files";
    default: break;
    }
    if (code > 0)
        return "it reported its own error (code " + std::to_string(code) + ")";
    return "it reported error code " + std::to_string(code);
}

std::string loadError(DWORD e)
{
    switch (e) {
    case ERROR_BAD_EXE_FORMAT:
        return "This plug-in is built for 32-bit programs. PhotoEditorPlus is 64-bit and can only use 64-bit (x64) plug-ins.";
    case ERROR_MOD_NOT_FOUND:
        return "This plug-in needs another file (a DLL) that isn't on this computer. Reinstall the plug-in, or copy its "
               "extra files into the same folder.";
    case ERROR_ACCESS_DENIED:
        return "Windows blocked access to this plug-in file. Check that it isn't blocked (right-click > Properties > Unblock).";
    case ERROR_DLL_INIT_FAILED:
        return "The plug-in failed while starting up (it may need a licence or its own installer).";
    default:
        return "Windows could not load this plug-in (error " + std::to_string(e) + ").";
    }
}

int run(int argc, wchar_t** wargv)
{
    if (argc < 9)
        return 2;
    const std::wstring plugin = wargv[2];
    const std::string entry = narrow(wargv[3]);
    const std::wstring imagePath = wargv[4];
    const std::wstring paramsPath = wargv[5];
    const bool showDialog = wargv[6][0] == L'1';
    const unsigned fg = hexColor(narrow(wargv[7]).c_str()), bg = hexColor(narrow(wargv[8]).c_str());

    std::vector<unsigned char> file;
    if (!readFile(imagePath, file) || file.size() < 8) {
        fail(imagePath, "Could not read the image.");
        return 2;
    }
    std::memcpy(&g_w, file.data(), 4);
    std::memcpy(&g_h, file.data() + 4, 4);
    if (g_w <= 0 || g_h <= 0 || g_w > 30000 || g_h > 30000 || file.size() < 8 + size_t(g_w) * g_h * 3) {
        fail(imagePath, "The image is too large for plug-ins (they work up to 30000 pixels a side).");
        return 2;
    }
    g_src.assign(file.begin() + 8, file.begin() + 8 + size_t(g_w) * g_h * 3);
    g_img = g_src;

    SetDllDirectoryW(plugin.substr(0, plugin.find_last_of(L"\\/")).c_str());
    HMODULE mod = LoadLibraryW(plugin.c_str());
    if (!mod) {
        fail(imagePath, loadError(GetLastError()));
        return 2;
    }
    auto entryFn = reinterpret_cast<PluginEntry>(GetProcAddress(mod, entry.c_str()));
    if (!entryFn) {
        fail(imagePath, "This file doesn't look like a filter plug-in PhotoEditorPlus can run (its entry point \"" + entry
                            + "\" was not found).");
        return 2;
    }

    // A hidden window that plug-ins can use as the parent of their dialogs.
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"PhotoEditorPlus", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    g_platform.hwnd = intptr_t(owner);

    FilterRecord& r = g_rec;
    std::memset(&r, 0, sizeof(r));
    r.serial = 0;
    r.abortProc = testAbort;
    r.progressProc = progress;
    r.imageSize = Point16{int16_t(g_h), int16_t(g_w)};
    r.planes = 3;
    r.filterRect = Rect16{0, 0, int16_t(g_h), int16_t(g_w)};
    r.foreground = RGBColor16{uint16_t(((fg >> 16) & 255) * 257), uint16_t(((fg >> 8) & 255) * 257), uint16_t((fg & 255) * 257)};
    r.background = RGBColor16{uint16_t(((bg >> 16) & 255) * 257), uint16_t(((bg >> 8) & 255) * 257), uint16_t((bg & 255) * 257)};
    r.foreColor[0] = (unsigned char)((fg >> 16) & 255); r.foreColor[1] = (unsigned char)((fg >> 8) & 255); r.foreColor[2] = (unsigned char)(fg & 255);
    r.backColor[0] = (unsigned char)((bg >> 16) & 255); r.backColor[1] = (unsigned char)((bg >> 8) & 255); r.backColor[2] = (unsigned char)(bg & 255);
    r.maxSpace = 1 << 30;
    r.bufferSpace = 0;
    r.hostSig = 0x50455050; // 'PEPP'
    r.imageMode = 3;        // RGB
    r.imageHRes = 72 << 16;
    r.imageVRes = 72 << 16;
    r.wholeSize = r.imageSize;
    r.monitor.gamma = Fixed(1.8 * 65536);
    r.platformData = &g_platform;
    r.bufferProcs = &g_bufferProcs;
    r.resourceProcs = &g_resourceProcs;
    r.processEvent = processEvent;
    r.displayPixels = displayPixels;
    r.handleProcs = &g_handleProcs;
    r.supportsDummyChannels = 0;
    r.supportsAlternateLayouts = 0;
    r.filterCase = 1; // flat image, no selection
    r.advanceState = advanceState;
    r.supportsAbsolute = 0;
    r.supportsPadding = 1;
    r.inputPadding = -1;
    r.outputPadding = -1;
    r.maskPadding = -1;
    r.samplingSupport = 0;
    r.inputRate = 1 << 16;
    r.maskRate = 1 << 16;
    r.colorServices = colorServices;
    r.inLayerPlanes = 3;
    r.outLayerPlanes = 3;
    r.absLayerPlanes = 3;
    r.propertyProcs = &g_propertyProcs;
    r.inTileHeight = r.outTileHeight = r.absTileHeight = r.maskTileHeight = int16_t(g_h);
    r.inTileWidth = r.outTileWidth = r.absTileWidth = r.maskTileWidth = int16_t(g_w);
    r.depth = 8;

    // Saved settings from an earlier run.
    std::vector<unsigned char> saved;
    if (readFile(paramsPath, saved) && !saved.empty()) {
        r.parameters = newHandle(int32_t(saved.size()));
        if (void* p = GlobalLock(r.parameters)) {
            std::memcpy(p, saved.data(), saved.size());
            GlobalUnlock(r.parameters);
        }
    }

    intptr_t data = 0;
    int16_t result = 0;
    auto call = [&](int16_t selector) {
        result = 0;
        entryFn(selector, &r, &data, &result);
        return result;
    };
    if (showDialog || !r.parameters) {
        if (call(kSelParameters) != 0) {
            if (result == userCanceledErr)
                return 1;
            fail(imagePath, "The plug-in stopped while asking for its settings: " + explain(result) + ".");
            return 2;
        }
    }
    if (call(kSelPrepare) != 0) {
        fail(imagePath, "The plug-in could not get ready: " + explain(result) + ".");
        return 2;
    }
    if (call(kSelStart) != 0) {
        if (result == userCanceledErr)
            return 1;
        fail(imagePath, "The plug-in stopped before starting: " + explain(result) + ".");
        return 2;
    }
    for (int guard = 0; guard < 1000000; ++guard) {
        advanceState();
        if (rectEmpty(r.inRect) && rectEmpty(r.outRect) && rectEmpty(r.maskRect))
            break;
        if (call(kSelContinue) != 0) {
            if (result == userCanceledErr)
                return 1;
            fail(imagePath, "The plug-in stopped while working: " + explain(result) + ".");
            return 2;
        }
    }
    storeOutput();
    call(kSelFinish);

    // Keep the plug-in's settings for next time (Last Filter, smart filters).
    if (r.parameters) {
        const SIZE_T n = GlobalSize(r.parameters);
        if (void* p = GlobalLock(r.parameters)) {
            writeFile(paramsPath, p, n);
            GlobalUnlock(r.parameters);
        }
    }
    std::vector<unsigned char> out(8 + g_img.size());
    std::memcpy(out.data(), &g_w, 4);
    std::memcpy(out.data() + 4, &g_h, 4);
    std::memcpy(out.data() + 8, g_img.data(), g_img.size());
    if (!writeFile(imagePath, out.data(), out.size())) {
        fail(imagePath, "The plug-in's result could not be saved (is the disk full?).");
        return 2;
    }
    DestroyWindow(owner);
    return 0;
}

// Writes the crash reason next to the image (plain C, called from the exception filter).
const wchar_t* g_errPath = nullptr;
int noteCrash(unsigned long code)
{
    if (g_errPath) {
        char msg[256];
        const char* what = code == 0xC0000005 ? "it tried to use memory it doesn't own (access violation)"
                         : code == 0xC00000FD ? "it ran out of stack space"
                         : code == 0xC0000094 ? "it divided by zero"
                         : code == 0xC000001D ? "it used a processor instruction this computer doesn't have"
                                              : "an unexpected error";
        const int n = std::snprintf(msg, sizeof(msg), "The plug-in crashed: %s (exception 0x%08lX). Your image was not changed.",
                                    what, code);
        wchar_t path[1024];
        std::swprintf(path, 1024, L"%ls.err", g_errPath);
        if (FILE* f = _wfopen(path, L"wb")) {
            std::fwrite(msg, 1, size_t(n > 0 ? n : 0), f);
            std::fclose(f);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// Kept free of C++ objects so structured exception handling can catch a plug-in crash.
int guardedRun(int argc, wchar_t** argv)
{
    g_errPath = argc > 4 ? argv[4] : nullptr;
    __try {
        return run(argc, argv);
    } __except (noteCrash(GetExceptionCode())) {
        return 3;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2)
        return 2;
    const std::wstring cmd = argv[1];
    if (cmd == L"list" && argc >= 3) {
        FILE* out = _wfopen(argv[2], L"wb");
        if (!out)
            return 2;
        for (int i = 3; i < argc; ++i)
            listFolder(argv[i], out, 0);
        std::fclose(out);
        return 0;
    }
    if (cmd == L"run")
        return guardedRun(argc, argv);
    return 2;
}
