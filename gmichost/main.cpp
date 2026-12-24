// PhotoEditorPlus G'MIC helper: runs G'MIC filters in a process of its own.
//
// A filter that crashes, hangs or runs out of memory then never takes the editor down with it. No Qt here:
// the helper is built with GCC everywhere (on Windows through MinGW), because G'MIC needs GCC extensions.
//
// Started as: pepgmic <folder with gmic_stdlib.gmic and the .gmz files> <folder it may write to>
// Then it talks over stdin/stdout. Every message is: u64 length, u8 kind, payload (all numbers little endian,
// texts and byte blocks are u32 length + bytes, pictures are described at readImage).
//   in   'R' run:    u32 id, u32 seed, text variables, text command, bytes memory, u32 n, n pictures
//        'A' abort:  u32 id
//   out  'H' ready:  text version
//        'P' at work: u32 id, f32 percent (below 0 = unknown)
//        'D' done:   u32 id, text status, bytes memory, u32 n, n pictures
//        'E' failed: u32 id, u8 was it aborted, text message
#include "gmic.h" // (brings CImg.h along: the build sets gmic_core)

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
// (needs windows.h first)
#include <shellapi.h>
#else
#include <unistd.h>
#endif

namespace lib = gmic_library;

namespace {

FILE* g_out = nullptr; // the real stdout; whatever filters print goes to stderr
std::mutex g_outMutex;

std::mutex g_mutex; // guards the three below
std::condition_variable g_wake;
std::deque<std::string> g_jobs;
bool g_closed = false;

std::atomic<uint32_t> g_running{0};
bool g_abort = false; // G'MIC wants a plain bool; it only ever goes from false to true while a filter runs
float g_progress = -1;

struct Reader {
    const char* p;
    const char* end;
    bool ok = true;
    bool need(uint64_t n)
    {
        if (!ok || uint64_t(end - p) < n)
            ok = false;
        return ok;
    }
    template <class T> T num()
    {
        T v{};
        if (need(sizeof(T))) {
            std::memcpy(&v, p, sizeof(T));
            p += sizeof(T);
        }
        return v;
    }
    std::string bytes()
    {
        const uint32_t n = num<uint32_t>();
        if (!need(n))
            return {};
        std::string s(p, n);
        p += n;
        return s;
    }
};

template <class T> void put(std::string& s, T v) { s.append(reinterpret_cast<const char*>(&v), sizeof(T)); }
void putBytes(std::string& s, const char* data, size_t n)
{
    put(s, uint32_t(n));
    s.append(data, n);
}
void putText(std::string& s, const char* t) { putBytes(s, t ? t : "", t ? std::strlen(t) : 0); }

void send(char kind, const std::string& payload)
{
    std::lock_guard<std::mutex> lock(g_outMutex);
    const uint64_t n = payload.size() + 1;
    std::fwrite(&n, sizeof n, 1, g_out);
    std::fputc(kind, g_out);
    std::fwrite(payload.data(), 1, payload.size(), g_out);
    std::fflush(g_out);
}

// A picture: text name, u32 width, height, channels, u8 kind (0 = bytes, 1 = floats), pixels row by row with the
// channels of a pixel side by side. Values go from 0 to 255 either way.
bool readImage(Reader& r, lib::gmic_image<float>& img, lib::gmic_image<char>& name)
{
    const std::string n = r.bytes();
    const uint32_t w = r.num<uint32_t>(), h = r.num<uint32_t>(), c = r.num<uint32_t>();
    const uint8_t kind = r.num<uint8_t>();
    const uint64_t values = uint64_t(w) * h * c;
    if (!w || !h || !c || c > 4 || w > 300000 || h > 300000 || kind > 1 || !r.need(values * (kind ? 4 : 1)))
        return r.ok = false;
    img.assign(w, h, 1, c);
    name.assign(unsigned(n.size() + 1), 1, 1, 1);
    std::memcpy(name._data, n.c_str(), n.size() + 1);
    const uint64_t area = uint64_t(w) * h;
    if (kind == 0) {
        const auto* s = reinterpret_cast<const unsigned char*>(r.p);
        for (uint32_t k = 0; k < c; ++k) {
            float* d = img._data + area * k;
            for (uint64_t i = 0; i < area; ++i)
                d[i] = s[i * c + k];
        }
        r.p += values;
    } else {
        for (uint32_t k = 0; k < c; ++k) {
            float* d = img._data + area * k;
            for (uint64_t i = 0; i < area; ++i)
                std::memcpy(d + i, r.p + (i * c + k) * 4, 4);
        }
        r.p += values * 4;
    }
    return true;
}

void writeImage(std::string& out, const lib::gmic_image<float>& img, const lib::gmic_image<char>* name, bool floats)
{
    // The name can come back with or without its closing zero.
    size_t len = 0;
    if (name)
        while (len < size_t(name->_width) && name->_data[len])
            ++len;
    putBytes(out, name ? name->_data : "", len);
    const uint32_t w = img._width, h = img._height, c = img._spectrum < 4 ? img._spectrum : 4;
    put(out, w);
    put(out, h);
    put(out, c);
    put(out, uint8_t(floats ? 1 : 0));
    const uint64_t area = uint64_t(w) * h, layer = area * img._depth; // of a 3D volume only the front is kept
    const size_t at = out.size();
    out.resize(at + size_t(area * c * (floats ? 4 : 1)));
    for (uint32_t k = 0; k < c; ++k) {
        const float* s = img._data + layer * k;
        if (floats) {
            for (uint64_t i = 0; i < area; ++i)
                std::memcpy(&out[at + size_t(i * c + k) * 4], s + i, 4);
        } else {
            for (uint64_t i = 0; i < area; ++i) {
                const float v = s[i];
                out[at + size_t(i * c + k)] = char(v >= 255 ? 255 : v > 0 ? int(v + 0.5f) : 0); // (also turns "no number" into 0)
            }
        }
    }
}

std::string g_stdlib;
std::string g_own; // the only folder files are written to

void fail(uint32_t id, bool aborted, const char* why)
{
    std::string s;
    put(s, id);
    put(s, uint8_t(aborted));
    putText(s, why);
    send('E', s);
}

void runJob(const std::string& job)
{
    Reader r{job.data(), job.data() + job.size()};
    const uint32_t id = r.num<uint32_t>(), seed = r.num<uint32_t>();
    const std::string variables = r.bytes(), command = r.bytes(), memory = r.bytes();
    const uint32_t n = r.num<uint32_t>();
    if (!r.ok || n > 4096)
        return fail(id, false, "The request was damaged.");
    try {
        lib::gmic_list<float> images(n);
        lib::gmic_list<char> names(n);
        bool floats = false;
        for (uint32_t i = 0; i < n; ++i) {
            const char* start = r.p;
            if (!readImage(r, images[i], names[i]))
                return fail(id, false, "The request was damaged.");
            uint32_t nameLength;
            std::memcpy(&nameLength, start, 4);
            floats |= start[4 + nameLength + 12] == 1;
        }
        gmic g(variables.empty() ? nullptr : variables.c_str(), g_stdlib.c_str(), false, &g_progress, &g_abort, 0.0f);
        if (g_abort)
            return fail(id, true, "");
        if (!memory.empty()) {
            lib::gmic_image<char> m(unsigned(memory.size()), 1, 1, 1);
            std::memcpy(m._data, memory.data(), memory.size());
            if (*m._data == gmic_store)
                g.set_variable("_persistent", m);
            else
                g.set_variable("_persistent", '=', (memory + '\0').c_str());
        }
        g.set_variable("_host", '=', "photoeditorplus");
        g.set_variable("_tk", '=', "qt");
        cimg_library::cimg::srand(seed);
        g.run(command.c_str(), images, names);
        if (g_abort)
            return fail(id, true, "");
        std::string out;
        put(out, id);
        putText(out, g.status ? g.status._data : "");
        const lib::gmic_image<char> kept = g.get_variable("_persistent");
        size_t keptSize = kept._data ? size_t(kept._width) * kept._height * kept._depth * kept._spectrum : 0;
        if (keptSize && *kept._data != gmic_store)
            keptSize = std::strlen(kept._data);
        putBytes(out, kept._data, keptSize);
        uint32_t good = 0;
        for (unsigned i = 0; i < images._width; ++i)
            good += images[i]._data != nullptr;
        put(out, good);
        for (unsigned i = 0; i < images._width; ++i) {
            if (!images[i]._data)
                continue;
            writeImage(out, images[i], i < names._width ? &names[i] : nullptr, floats);
            images[i].assign();
        }
        send('D', out);
    } catch (gmic_exception& e) {
        fail(id, g_abort, e.what());
    } catch (std::bad_alloc&) {
        fail(id, g_abort, "Not enough memory.");
    } catch (std::exception& e) {
        fail(id, g_abort, e.what());
    } catch (...) {
        fail(id, g_abort, "Unknown problem.");
    }
}

void work()
{
    for (;;) {
        std::string job;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_wake.wait(lock, [] { return g_closed || !g_jobs.empty(); });
            if (g_jobs.empty())
                return;
            job.swap(g_jobs.front());
            g_jobs.pop_front();
            g_abort = false;
            g_progress = -1;
            uint32_t id = 0;
            if (job.size() >= 4)
                std::memcpy(&id, job.data(), 4);
            g_running = id;
        }
        runJob(job);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_running = 0;
    }
}

bool readExactly(void* to, size_t n) { return std::fread(to, 1, n, stdin) == n; }

void listen()
{
    for (;;) {
        uint64_t n = 0;
        if (!readExactly(&n, sizeof n) || n < 1 || n > (uint64_t(1) << 40))
            break;
        char kind = 0;
        if (!readExactly(&kind, 1))
            break;
        std::string body;
        try {
            body.resize(size_t(n - 1));
        } catch (std::bad_alloc&) {
            std::fprintf(stderr, "not enough memory for a request\n");
            std::_Exit(3);
        }
        if (n > 1 && !readExactly(&body[0], size_t(n - 1)))
            break;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (kind == 'R') {
            g_jobs.push_back(std::move(body));
            g_wake.notify_all();
        } else if (kind == 'A' && body.size() >= 4) {
            uint32_t id;
            std::memcpy(&id, body.data(), 4);
            for (auto it = g_jobs.begin(); it != g_jobs.end(); ++it)
                if (it->size() >= 4 && !std::memcmp(it->data(), &id, 4)) {
                    g_jobs.erase(it);
                    fail(id, true, "");
                    break;
                }
            if (g_running == id)
                g_abort = true;
        }
    }
    // The editor is gone: nobody waits for an answer any more.
    std::_Exit(0);
}

int start(const std::string& data, const std::string& own)
{
    g_own = own;
    // G'MIC looks for its files in the first folder and may keep things in the second.
#ifdef _WIN32
    _putenv_s("GMIC_CACHE_PATH", (data + "/").c_str());
    _putenv_s("GMIC_PATH", own.c_str());
    _putenv_s("TMP", own.c_str());
#else
    setenv("GMIC_CACHE_PATH", (data + "/").c_str(), 1);
    setenv("GMIC_PATH", own.c_str(), 1);
    setenv("TMP", own.c_str(), 1);
#endif
    cimg_library::cimg::network_mode(false); // never fetch anything from the internet
    cimg_library::cimg::exception_mode(0);
    if (FILE* f = cimg_library::cimg::std_fopen((data + "/gmic_stdlib.gmic").c_str(), "rb")) {
        char buffer[65536];
        for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;)
            g_stdlib.append(buffer, n);
        std::fclose(f);
    }
    if (g_stdlib.size() < 1000) {
        std::fprintf(stderr, "gmic_stdlib.gmic is missing in %s\n", data.c_str());
        return 2;
    }
    std::string hello;
    putText(hello, cimg_str2(gmic_version));
    send('H', hello);
    std::thread(listen).detach();
    std::thread([] {
        float last = -2;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const uint32_t id = g_running;
            const float now = g_progress;
            if (!id || now == last)
                continue;
            last = now;
            std::string s;
            put(s, id);
            put(s, now);
            send('P', s);
        }
    }).detach();
    work();
    return 0;
}

} // namespace

// (CImg.h and gmic.cpp ask before they write, make or delete anything)
bool pep_may_write(const char* path)
{
    std::string p = path ? path : "";
    for (char& c : p)
        if (c == '\\')
            c = '/';
    return !g_own.empty() && p.compare(0, g_own.size(), g_own) == 0 && p.size() > g_own.size() && p[g_own.size()] == '/'
        && p.find("..") == std::string::npos;
}

#ifdef _WIN32
int main()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    int argc = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        // G'MIC opens files with plain char paths. The manifest makes those UTF-8 from Windows 10 1903 on;
        // before that, a folder with letters outside the code page is reached through its short name.
        std::wstring path = wide[i];
        if (GetACP() != CP_UTF8) {
            wchar_t brief[MAX_PATH * 4];
            const DWORD got = GetShortPathNameW(wide[i], brief, DWORD(sizeof brief / sizeof *brief));
            if (got > 0 && got < sizeof brief / sizeof *brief)
                path = brief;
        }
        const int n = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(n > 0 ? n : 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, &s[0], n, nullptr, nullptr);
        s.resize(std::strlen(s.c_str()));
        for (char& c : s)
            if (c == '\\')
                c = '/';
        args.push_back(s);
    }
    const int keep = _dup(1);
    _dup2(2, 1);
    _setmode(keep, _O_BINARY);
    _setmode(0, _O_BINARY);
    g_out = _fdopen(keep, "wb");
#else
int main(int argc, char** argv)
{
    std::vector<std::string> args(argv, argv + argc);
    const int keep = dup(1);
    dup2(2, 1);
    g_out = fdopen(keep, "wb");
#endif
    if (args.size() < 3 || !g_out) {
        std::fprintf(stderr, "usage: pepgmic <data folder> <own folder>\n");
        return 2;
    }
    return start(args[1], args[2]);
}
