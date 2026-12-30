// A stand-in for stable-diffusion.cpp with the same functions, for checks without gigabytes of models. It is as strict about
// the options as the real one, takes a moment for every step, and paints flat colors: green where something new goes,
// a red square on the picture that is changed, blue when it is given no picture at all. Asked for layers, it cuts two rectangles out.
#define SD_BUILD_SHARED_LIB
#define SD_BUILD_DLL
#include "stable-diffusion.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

struct sd_tensor_t {
    sd_tensor_type_t type;
    std::vector<int64_t> shape;
    std::vector<unsigned char> data;
};
struct sd_opt {
    bool image = false;
    std::map<std::string, std::string> texts;
    std::map<std::string, int64_t> ints;
    std::map<std::string, std::vector<sd_tensor_t>> pictures;
    size_t sigmas = 0;
    std::string lora;
};
struct sd_ctx_t {
    sd_opt options;
    sd_generation_progress_cb_t progress = nullptr;
    void* data = nullptr;
    std::atomic<bool> cancelled{false};
};
struct sd_result {
    sd_tensor_t image;
    std::vector<sd_tensor_t> layers; // instead of it
};

namespace {
thread_local std::string g_error;
sd_log_cb_t g_log = nullptr;
bool g_stuck = false; // the real one never lets go of the card's lock after an error there: whatever touches the card then ends the program
void touchCard()
{
    if (g_stuck)
        std::abort();
}
sd_status_t fail(sd_status_t s, const std::string& why)
{
    g_error = why;
    return s;
}
sd_status_t known(const sd_opt_t* o, const char* key)
{
    static const std::set<std::string> model = {"diffusion_model_path", "llm_path", "llm_vision_path", "vae_path", "model_args", "backend", "n_threads",
                                                "max_vram", "max_ram", "diffusion_flash_attn"};
    static const std::set<std::string> image = {"prompt", "width", "height", "seed", "strength", "sample.steps", "sample.method", "sample.sigmas",
                                                "sample.guidance.txt_cfg", "sample.flow_shift", "qwen_image_layers", "ref_images", "init_image", "mask_image", "loras",
                                                "vae_tiling.enabled", "vae_tiling.tile_size_w", "vae_tiling.tile_size_h", "vae_tiling.target_overlap"};
    if (!(o->image ? image : model).count(key))
        return fail(SD_STATUS_UNKNOWN_KEY, std::string("unknown option ") + key);
    g_error.clear();
    return SD_STATUS_OK;
}
bool there(const std::string& path)
{
#ifdef _WIN32
    int n = 0;
    std::wstring w; // paths are UTF-8
    for (size_t i = 0; i < path.size();) {
        const unsigned char c = (unsigned char)path[i];
        n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        unsigned v = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; k < n && i + k < path.size(); ++k)
            v = v << 6 | ((unsigned char)path[i + k] & 0x3F);
        w += (wchar_t)v;
        i += n;
    }
    return std::ifstream(w.c_str(), std::ios::binary).good();
#else
    return std::ifstream(path, std::ios::binary).good();
#endif
}
} // namespace

extern "C" {

SD_API const char* sd_get_last_error(void) { return g_error.c_str(); }
SD_API sd_tensor_t* sd_tensor_create(sd_tensor_type_t type, size_t rank, const int64_t* shape, const void* data, size_t size)
{
    size_t want = 1;
    for (size_t i = 0; i < rank; ++i)
        want *= size_t(shape[i]);
    if (type != SD_TENSOR_U8 || want != size) {
        g_error = "wrong size";
        return nullptr;
    }
    const unsigned char* p = static_cast<const unsigned char*>(data);
    return new sd_tensor_t{type, {shape, shape + rank}, {p, p + size}};
}
SD_API void sd_tensor_free(sd_tensor_t* t) { delete t; }
SD_API sd_tensor_type_t sd_tensor_type(const sd_tensor_t* t) { return t->type; }
SD_API size_t sd_tensor_rank(const sd_tensor_t* t) { return t->shape.size(); }
SD_API int64_t sd_tensor_dim(const sd_tensor_t* t, size_t axis) { return t->shape.at(axis); }
SD_API size_t sd_tensor_byte_size(const sd_tensor_t* t) { return t->data.size(); }
SD_API const void* sd_tensor_data(const sd_tensor_t* t) { return t->data.data(); }

SD_API sd_ctx_opt_t* sd_ctx_opt_create(void) { return new sd_opt; }
SD_API sd_img_gen_opt_t* sd_img_gen_opt_create(void)
{
    auto* o = new sd_opt;
    o->image = true;
    return o;
}
SD_API void sd_opt_free(sd_opt_t* o) { delete o; }
SD_API sd_status_t sd_opt_set_bool(sd_opt_t* o, const char* key, bool) { return known(o, key); }
SD_API sd_status_t sd_opt_set_float(sd_opt_t* o, const char* key, double) { return known(o, key); }
SD_API sd_status_t sd_opt_set_int(sd_opt_t* o, const char* key, int64_t v)
{
    o->ints[key] = v;
    return known(o, key);
}
SD_API sd_status_t sd_opt_set_string(sd_opt_t* o, const char* key, const char* v)
{
    o->texts[key] = v;
    return known(o, key);
}
SD_API sd_status_t sd_opt_set_tensor(sd_opt_t* o, const char* key, const sd_tensor_t* t)
{
    o->pictures[key] = {*t};
    return known(o, key);
}
SD_API sd_status_t sd_opt_set_tensors(sd_opt_t* o, const char* key, const sd_tensor_t* const* t, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        o->pictures[key].push_back(*t[i]);
    return known(o, key);
}
SD_API sd_status_t sd_opt_set_floats(sd_opt_t* o, const char* key, const float* v, size_t n)
{
    if (n < 2 || v[n - 1] != 0)
        return fail(SD_STATUS_OUT_OF_RANGE, "sigmas end in zero");
    o->sigmas = n;
    return known(o, key);
}
SD_API sd_status_t sd_opt_set_loras(sd_opt_t* o, const char* key, const sd_lora_t* v, size_t n)
{
    if (n)
        o->lora = v[0].path;
    return known(o, key);
}

SD_API sd_status_t sd_ctx_create(const sd_ctx_opt_t* o, sd_ctx_t** out)
{
    touchCard();
    *out = new sd_ctx_t;
    (*out)->options = *o;
    return SD_STATUS_OK;
}
SD_API void sd_ctx_free(sd_ctx_t* c)
{
    touchCard();
    delete c;
}
SD_API void sd_cancel_generation(sd_ctx_t* c, enum sd_cancel_mode_t mode) { c->cancelled = mode == SD_CANCEL_ALL; }
SD_API sd_status_t sd_ctx_set_progress_callback(sd_ctx_t* c, sd_generation_progress_cb_t cb, void* data, const sd_progress_options_t*)
{
    c->progress = cb;
    c->data = data;
    return SD_STATUS_OK;
}

SD_API sd_status_t sd_generate_image(sd_ctx_t* c, const sd_img_gen_opt_t* o, sd_result_t** out)
{
    touchCard();
    *out = nullptr;
    c->cancelled = false;
    for (const char* key : {"diffusion_model_path", "llm_path", "llm_vision_path", "vae_path"}) {
        const auto it = c->options.texts.find(key);
        if (it != c->options.texts.end() && !there(it->second))
            return fail(SD_STATUS_LOAD_FAILED, "can't open " + it->second);
    }
    if (!o->lora.empty() && !there(o->lora))
        return fail(SD_STATUS_LOAD_FAILED, "can't open " + o->lora);
    const std::string prompt = o->texts.count("prompt") ? o->texts.at("prompt") : std::string();
    if (prompt.find("run out") != std::string::npos && o->ints.at("width") > 600)
        return fail(SD_STATUS_OUT_OF_MEMORY, "not enough memory");
    if (prompt.find("reset the driver") != std::string::npos && o->ints.at("width") > 900) { // as the real one tells it: first in the log, then something else
        g_stuck = true;
        if (g_log)
            g_log(SD_LOG_ERROR, "vae graph execution failed on Vulkan0: vk::Queue::submit: ErrorDeviceLost", nullptr);
        return prompt.find("and stop") != std::string::npos ? fail(SD_STATUS_CANCELLED, "cancelled") : fail(SD_STATUS_GENERATION_FAILED, "VAE did not return pixels");
    }
    if (prompt.find("refuse the work") != std::string::npos && o->ints.at("width") > 900) {
        g_stuck = true;
        if (g_log)
            g_log(SD_LOG_ERROR, "diffusion graph execution failed on Vulkan0: vk::Queue::submit: ErrorOutOfDeviceMemory", nullptr);
        return fail(SD_STATUS_OUT_OF_MEMORY, "not enough memory");
    }
    const int64_t w = o->ints.at("width"), h = o->ints.at("height"), steps = o->ints.at("sample.steps");
    if (o->sigmas && int64_t(o->sigmas) != steps + 1)
        return fail(SD_STATUS_INVALID_ARGUMENT, "steps and sigmas differ");
    if (prompt.find("hang") != std::string::npos) // a step that doesn't end, and doesn't hear Cancel
        std::this_thread::sleep_for(std::chrono::seconds(60));
    for (int64_t s = 0; s <= steps; ++s) {
        const sd_generation_progress_t p{"sampling", "", "step", s, steps, nullptr};
        if (c->progress)
            c->progress(&p, c->data);
        if (c->cancelled)
            return fail(SD_STATUS_CANCELLED, "cancelled");
        std::this_thread::sleep_for(std::chrono::milliseconds(prompt.find("slowly") != std::string::npos ? 400 : 5));
    }
    auto* r = new sd_result;
    r->image = {SD_TENSOR_U8, {3, w, h}, std::vector<unsigned char>(size_t(w * h * 3))};
    auto picture = [&](const char* key) -> const sd_tensor_t* {
        const auto it = o->pictures.find(key);
        return it == o->pictures.end() || it->second.empty() ? nullptr : &it->second[0];
    };
    const sd_tensor_t *keep = picture("init_image"), *hole = picture("mask_image"), *ref = picture("ref_images");
    for (const sd_tensor_t* t : {keep, hole, ref})
        if (t && (t->shape[1] != w || t->shape[2] != h)) {
            delete r;
            return fail(SD_STATUS_INVALID_ARGUMENT, "a picture has another size");
        }
    if (o->ints.count("qwen_image_layers")) { // the whole picture again, what is behind (gray where things were), the things, and empty ones
        if (!ref) {
            delete r;
            return fail(SD_STATUS_INVALID_ARGUMENT, "no picture to take apart");
        }
        const bool empty = o->ints.count("seed") && o->ints.at("seed") == 4242; // the real model does that now and then
        for (int64_t l = 0; l <= o->ints.at("qwen_image_layers"); ++l) {
            sd_tensor_t t{SD_TENSOR_U8, {4, w, h}, std::vector<unsigned char>(size_t(w * h * 4))};
            for (int64_t y = 0; y < h; ++y)
                for (int64_t x = 0; x < w; ++x) {
                    const size_t i = size_t(y * w + x);
                    const bool thing = (x >= w / 8 && x < w * 3 / 8 && y >= h / 4 && y < h * 3 / 4) || (x >= w * 5 / 8 && x < w * 7 / 8 && y >= h / 4 && y < h / 2);
                    for (int c = 0; c < 3; ++c)
                        t.data[i * 4 + c] = l == 1 && thing ? 128 : ref->data[i * 3 + c];
                    t.data[i * 4 + 3] = !empty && (l < 2 || (l == 2 && thing)) ? 255 : 0;
                }
            r->layers.push_back(t);
        }
        *out = r;
        return SD_STATUS_OK;
    }
    const unsigned char blue[3] = {30, 60, 220}, green[3] = {20, 200, 40}, red[3] = {220, 20, 20};
    for (int64_t y = 0; y < h; ++y)
        for (int64_t x = 0; x < w; ++x) {
            const size_t i = size_t(y * w + x);
            const unsigned char* from = blue;
            if (keep && hole)
                from = hole->data[i] >= 128 ? green : &keep->data[i * 3];
            else if (ref)
                from = x > w * 3 / 8 && x < w * 5 / 8 && y > h * 3 / 8 && y < h * 5 / 8 ? red : &ref->data[i * 3];
            std::memcpy(&r->image.data[i * 3], from, 3);
        }
    *out = r;
    return SD_STATUS_OK;
}
SD_API size_t sd_result_get_image_count(const sd_result_t* r) { return !r ? 0 : r->layers.empty() ? 1 : r->layers.size(); }
SD_API const sd_tensor_t* sd_result_get_image(const sd_result_t* r, size_t i) { return r->layers.empty() ? &r->image : &r->layers.at(i); }
SD_API void sd_result_free(sd_result_t* r) { delete r; }
SD_API void sd_set_log_callback(sd_log_cb_t cb, void*, bool) { g_log = cb; }
SD_API size_t sd_list_devices(char* buffer, size_t size)
{
    const char list[] = "CPU\tProcessor\nVulkan0\tStand-in card\n";
    if (buffer && size) {
        std::strncpy(buffer, list, size - 1);
        buffer[size - 1] = 0;
    }
    return sizeof(list) - 1;
}
SD_API bool sd_device_memory(const char* device, size_t* free, size_t* total)
{
    if (!device || std::string(device) != "Vulkan0")
        return false;
    *free = size_t(11) << 30;
    *total = size_t(12) << 30;
    return true;
}
SD_API const char* sd_version(void) { return "stand-in"; }

} // extern "C"
