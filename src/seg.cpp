// seg.cpp — onnxruntime C API + native compositing.
// Model: mediapipe selfie-segmentation landscape (vendored in models/, 0.46MB,
// from onnx-community/mediapipe_selfie_segmentation_landscape). Optimum-style
// export: float 1/255 rescale, input 1x3x144x256 NCHW, output 1x1x144x256.
// We introspect tensor shapes at runtime instead of trusting the export.
#ifdef CC_BG
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "seg.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <onnxruntime_c_api.h>

namespace fs = std::filesystem;
namespace seg {

// ---- tiny helpers ----------------------------------------------------------
static unsigned char clamp255(float v) {
    return v < 0 ? 0 : (v > 255 ? 255 : (unsigned char)v);
}

// bilinear sample of a float mask (hw) at (x, y) in output coords
static float sample_mask(const float* m, int mw, int mh, float x, float y) {
    x = x < 0 ? 0 : (x > mw - 1 ? mw - 1 : x);
    y = y < 0 ? 0 : (y > mh - 1 ? mh - 1 : y);
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < mw ? x0 + 1 : mw - 1;
    int y1 = y0 + 1 < mh ? y0 + 1 : mh - 1;
    float fx = x - x0, fy = y - y0;
    float a = m[y0 * mw + x0], b = m[y0 * mw + x1];
    float c = m[y1 * mw + x0], d = m[y1 * mw + x1];
    return a * (1 - fx) * (1 - fy) + b * fx * (1 - fy) +
           c * (1 - fx) * fy + d * fx * fy;
}

// cheap "gaussian": downscale 8x nearest, upscale bilinear (background blur)
static void blur_rgb(const unsigned char* src, int w, int h,
                     std::vector<unsigned char>& dst) {
    int sw = w / 8 > 1 ? w / 8 : 1, sh = h / 8 > 1 ? h / 8 : 1;
    std::vector<unsigned char> small((size_t)sw * sh * 3);
    for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) {
            int sx = x * 8 < w ? x * 8 : w - 1;
            int sy = y * 8 < h ? y * 8 : h - 1;
            memcpy(&small[((size_t)y * sw + x) * 3],
                   src + ((size_t)sy * w + sx) * 3, 3);
        }
    dst.resize((size_t)w * h * 3);
    for (int y = 0; y < h; ++y) {
        float sy = (float)y / h * sh - 0.5f;
        sy = sy < 0 ? 0 : (sy > sh - 1 ? sh - 1 : sy);
        int y0 = (int)sy, y1 = y0 + 1 < sh ? y0 + 1 : sh - 1;
        float fy = sy - y0;
        for (int x = 0; x < w; ++x) {
            float sx = (float)x / w * sw - 0.5f;
            sx = sx < 0 ? 0 : (sx > sw - 1 ? sw - 1 : sx);
            int x0 = (int)sx, x1 = x0 + 1 < sw ? x0 + 1 : sw - 1;
            float fx = sx - x0;
            for (int c = 0; c < 3; ++c) {
                float a = small[((size_t)y0 * sw + x0) * 3 + c];
                float b = small[((size_t)y0 * sw + x1) * 3 + c];
                float d = small[((size_t)y1 * sw + x0) * 3 + c];
                float e = small[((size_t)y1 * sw + x1) * 3 + c];
                dst[((size_t)y * w + x) * 3 + c] =
                    clamp255(a * (1 - fx) * (1 - fy) + b * fx * (1 - fy) +
                             d * (1 - fx) * fy + e * fx * fy);
            }
        }
    }
}

static bool load_image_rgb(const std::string& path, int w, int h,
                           std::vector<unsigned char>& out) {
    // JPG/PNG via vendored stb_image (single header, public domain); raw PPM
    // (P6) as the dependency-free fallback.
    int pw = 0, ph = 0, ch = 0;
    unsigned char* pix = stbi_load(path.c_str(), &pw, &ph, &ch, 3);
    if (pix) {
        out.resize((size_t)w * h * 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int sx = x * pw / w, sy = y * ph / h;
                memcpy(&out[((size_t)y * w + x) * 3],
                       pix + ((size_t)sy * pw + sx) * 3, 3);
            }
        stbi_image_free(pix);
        return true;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::string magic;
    f >> magic;
    if (magic != "P6") return false;
    int mh = 0, mv = 0;
    f >> pw >> mh >> mv;
    f.get();
    if (pw <= 0 || mh <= 0) return false;
    std::vector<unsigned char> raw((size_t)pw * mh * 3);
    f.read((char*)raw.data(), raw.size());
    if ((size_t)f.gcount() != raw.size()) return false;
    out.resize((size_t)w * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int sx = x * pw / w, sy = y * mh / h;
            memcpy(&out[((size_t)y * w + x) * 3], &raw[((size_t)sy * pw + sx) * 3], 3);
        }
    return true;
}

// ---- ort state -------------------------------------------------------------
struct OrtState {
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    std::vector<float> input;      // 1x3xmhxmw
    std::vector<float> output;     // mask
    int mw = 0, mh = 0;
    bool nchw = true;
    std::string input_name, output_name;
};

// Load onnxruntime at runtime (no link-time dependency): the binary stays
// small and ort stays optional. Search: CURVECAST_ORT_LIB env, then exe dir,
// then cwd, then the system loader.
static const OrtApiBase* load_ort(std::string* err) {
    using GetApiBaseFn = const OrtApiBase* (*)();
#ifdef _WIN32
    std::vector<std::string> candidates;
    if (const char* env = std::getenv("CURVECAST_ORT_LIB")) candidates.push_back(env);
    candidates.push_back("onnxruntime.dll");
    for (const auto& p : candidates) {
        HMODULE h = LoadLibraryA(p.c_str());
        if (!h) continue;
        auto f = (GetApiBaseFn)GetProcAddress(h, "OrtGetApiBase");
        if (f) return f();
    }
    if (err) *err = "onnxruntime.dll not found (set CURVECAST_ORT_LIB)";
    return nullptr;
#else
    std::vector<std::string> candidates;
    if (const char* env = std::getenv("CURVECAST_ORT_LIB")) candidates.push_back(env);
    candidates.push_back("libonnxruntime.so.1");
    candidates.push_back("libonnxruntime.so");
    for (const auto& p : candidates) {
        void* h = dlopen(p.c_str(), RTLD_LAZY | RTLD_GLOBAL);
        if (!h) continue;
        auto f = (GetApiBaseFn)dlsym(h, "OrtGetApiBase");
        if (f) return f();
    }
    if (err) *err = "libonnxruntime not found (set CURVECAST_ORT_LIB)";
    return nullptr;
#endif
}

bool supported(const std::string& model_path) {
    std::error_code ec;
    std::string err;
    return fs::exists(model_path, ec) && !ec && load_ort(&err) != nullptr;
}

SegProcessor::SegProcessor(Proc* capture, Proc* encoder_sink, Proc* virtual_sink,
                           int width, int height, const std::string& model_path,
                           const BgParams& params, Proc* bg_proc)
    : capture_(capture), encoder_sink_(encoder_sink), virtual_sink_(virtual_sink),
      w_(width), h_(height), model_path_(model_path), params_(params),
      bg_proc_(bg_proc) {}

SegProcessor::~SegProcessor() { stop(); delete (OrtState*)state_; }

void SegProcessor::start() {
    thread_ = std::thread([this] { run(); });
}

void SegProcessor::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (bg_thread_.joinable()) bg_thread_.join();
    if (capture_) {
        capture_->terminate();
        capture_->wait_exit(2000);
        delete capture_;
        capture_ = nullptr;
    }
}

void SegProcessor::bg_reader_loop() {
    // background video decoder: keep only the latest decoded frame
    size_t frame = (size_t)w_ * h_ * 3;
    std::vector<unsigned char> buf(frame);
    while (!stop_) {
        long n = bg_proc_->read_stdout(buf.data(), frame);
        if (n <= 0) break;
        std::lock_guard<std::mutex> lk(bg_mu_);
        latest_bg_.swap(buf);
        bg_ready_ = true;
        buf = std::vector<unsigned char>(frame);  // reuse storage
        buf.resize(frame);
    }
}

void SegProcessor::run() {
    // chroma key mode: pure color math, NO model, NO onnxruntime
    if (params_.mode == "key") {
        std::vector<unsigned char> buf((size_t)w_ * h_ * 3), out((size_t)w_ * h_ * 3);
        while (!stop_) {
            size_t got = 0;
            while (got < buf.size() && !stop_) {
                long n = capture_->read_stdout(buf.data() + got, buf.size() - got);
                if (n <= 0) { break; }
                got += (size_t)n;
            }
            if (stop_ || got < buf.size()) break;
            int tol2 = params_.key_tol * params_.key_tol;
            for (size_t i = 0; i + 2 < buf.size(); i += 3) {
                int dr = buf[i] - params_.key[0], dg = buf[i + 1] - params_.key[1];
                int db = buf[i + 2] - params_.key[2];
                bool is_key = dr * dr + dg * dg + db * db < tol2;
                if (is_key) {
                    buf[i] = params_.color[0];
                    buf[i + 1] = params_.color[1];
                    buf[i + 2] = params_.color[2];
                }
            }
            encoder_sink_->write_stdin(std::string((char*)buf.data(), buf.size()));
            if (virtual_sink_)
                virtual_sink_->write_stdin(std::string((char*)buf.data(), buf.size()));
        }
        std::fprintf(stderr, "[seg] key stream ended\n");
        encoder_sink_->close_stdin();
        if (virtual_sink_) virtual_sink_->close_stdin();
        return;
    }

    auto* st = new OrtState();
    state_ = st;
    std::string lib_err;
    const OrtApiBase* base = load_ort(&lib_err);
    if (!base) { error = lib_err; failed = true; return; }
    st->api = base->GetApi(ORT_API_VERSION);
    if (!st->api) { error = "onnxruntime API not available"; failed = true; return; }
    if (st->api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "curvecut", &st->env)) {
        error = "ort: CreateEnv failed"; failed = true;
        encoder_sink_->close_stdin(); return;
    }
    OrtSessionOptions* opts = nullptr;
    if (st->api->CreateSessionOptions(&opts)) {
        error = "ort: CreateSessionOptions failed"; failed = true;
        encoder_sink_->close_stdin(); return;
    }
    st->api->SetIntraOpNumThreads(opts, 2);
#ifdef _WIN32
    // ORTCHAR_T is wchar_t on Windows, char elsewhere
    std::wstring wpath = std::filesystem::path(model_path_).wstring();
    if (st->api->CreateSession(st->env, wpath.c_str(), opts, &st->session)) {
        error = "ort: cannot load model " + model_path_; failed = true; return;
    }
#else
    if (st->api->CreateSession(st->env, model_path_.c_str(), opts, &st->session)) {
        error = "ort: cannot load model " + model_path_; failed = true;
        encoder_sink_->close_stdin(); return;
    }
#endif
    st->api->ReleaseSessionOptions(opts);

    // introspect I/O: works across optimum/mediapipe export variants
    OrtAllocator* alloc = nullptr;
    st->api->GetAllocatorWithDefaultOptions(&alloc);
    char* in_name = nullptr;
    char* out_name = nullptr;
    st->api->SessionGetInputName(st->session, 0, alloc, &in_name);
    st->api->SessionGetOutputName(st->session, 0, alloc, &out_name);
    st->input_name = in_name ? in_name : "input";
    st->output_name = out_name ? out_name : "output";
    if (in_name) st->api->AllocatorFree(alloc, in_name);
    if (out_name) st->api->AllocatorFree(alloc, out_name);

    OrtTypeInfo* ti = nullptr;
    st->api->SessionGetInputTypeInfo(st->session, 0, &ti);
    const OrtTensorTypeAndShapeInfo* tsi = nullptr;
    st->api->CastTypeInfoToTensorInfo(ti, &tsi);
    size_t ndim = 0;
    std::vector<int64_t> dims;
    if (tsi) {
        st->api->GetDimensionsCount(tsi, &ndim);
        dims.resize(ndim);
        st->api->GetDimensions(tsi, dims.data(), ndim);
    }
    st->api->ReleaseTypeInfo(ti);
    if (dims.size() < 3) {
        error = "ort: unexpected model input shape"; failed = true;
        encoder_sink_->close_stdin(); return;
    }
    st->nchw = dims[1] == 3; // 1x3xHxW vs 1xHxWx3
    if (st->nchw) { st->mh = (int)dims[2]; st->mw = (int)dims[3]; }
    else          { st->mh = (int)dims[1]; st->mw = (int)dims[2]; }
    if (st->mh <= 0 || st->mw <= 0) { st->mh = 144; st->mw = 256; st->nchw = true; }
    st->input.assign((size_t)3 * st->mh * st->mw, 0.f);

    if (params_.mode == "image" && !load_image_rgb(params_.image_path, w_, h_, bg_image_)) {
        error = "cannot load background image (JPG/PNG/PPM): " + params_.image_path;
        failed = true;
        encoder_sink_->close_stdin(); return;
    }
    if (params_.mode == "video") {
        if (!bg_proc_) {
            error = "video background selected but no decoder running";
            failed = true;
            encoder_sink_->close_stdin(); return;
        }
        latest_bg_.assign((size_t)w_ * h_ * 3, 0);
        bg_thread_ = std::thread([this] { bg_reader_loop(); });
    }

    std::fprintf(stderr, "[seg] thread up, model %s (%dx%d)\n",
                 model_path_.c_str(), st->mw, st->mh);
    const size_t frame = (size_t)w_ * h_ * 3;
    std::vector<unsigned char> buf(frame);
    std::vector<unsigned char> out(frame);
    std::vector<unsigned char> blurred;
    std::vector<float> last_mask;
    int omw = 0, omh = 0;
    int frames = 0;
    bench_ms_ = 0; bench_n_ = 0;
    while (!stop_ && !failed) {
        size_t got = 0;
        bool eof = false;
        while (got < frame && !stop_) {
            long n = capture_->read_stdout(buf.data() + got, frame - got);
            if (n <= 0) {
                // clean end of the capture stream, not an error
                std::fprintf(stderr, "[seg] capture EOF after %d frames\n", frames);
                eof = true;
                break;
            }
            got += (size_t)n;
        }
        if (stop_ || failed || eof) break;
        // run the model every N frames; reuse the last mask in between
        bool infer = (frames % params_.every_n) == 0 || last_mask.empty();
        if (!process_frame(buf.data(), out, infer, &last_mask, &omw, &omh)) {
            std::fprintf(stderr, "[seg] process_frame failed: %s\n", error.c_str());
            break;
        }
        frames++;
        encoder_sink_->write_stdin(std::string((char*)out.data(), out.size()));
    }
    // end of stream: the sinks must see EOF or they wait for frames forever
    if (bench_n_)
        std::fprintf(stderr, "[seg] inference avg %.1f ms/frame over %d inferences\n",
                     bench_ms_ / bench_n_, bench_n_);
    std::fprintf(stderr, "[seg] closing sink stdin\n");
    encoder_sink_->close_stdin();
    if (virtual_sink_) virtual_sink_->close_stdin();
}

bool SegProcessor::process_frame(const unsigned char* rgb,
                                 std::vector<unsigned char>& out,
                                 bool infer, std::vector<float>* last_mask,
                                 int* last_w, int* last_h) {
    auto* st = (OrtState*)state_;
    std::vector<unsigned char> blurred;
    const int mw = st->mw, mh = st->mh;
    // fill input (rescale 1/255; optimum exports are NCHW float)
    for (int y = 0; y < mh; ++y)
        for (int x = 0; x < mw; ++x) {
            int sx = x * w_ / mw, sy = y * h_ / mh;
            const unsigned char* px = rgb + ((size_t)sy * w_ + sx) * 3;
            if (st->nchw) {
                st->input[((size_t)0 * mh * mw + (size_t)y * mw + x)] = px[0] / 255.f;
                st->input[((size_t)1 * mh * mw + (size_t)y * mw + x)] = px[1] / 255.f;
                st->input[((size_t)2 * mh * mw + (size_t)y * mw + x)] = px[2] / 255.f;
            } else {
                size_t o = ((size_t)y * mw + x) * 3;
                st->input[o] = px[0] / 255.f;
                st->input[o + 1] = px[1] / 255.f;
                st->input[o + 2] = px[2] / 255.f;
            }
        }

    if (!infer) {
        // reuse the cached mask; only the composite runs
        return compose(rgb, out, last_mask->data(), *last_w, *last_h);
    }

    OrtMemoryInfo* minfo = nullptr;
    st->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &minfo);
    OrtValue* tin = nullptr;
    std::vector<int64_t> in_shape = st->nchw
        ? std::vector<int64_t>{1, 3, mh, mw}
        : std::vector<int64_t>{1, mh, mw, 3};
    bool bad = st->api->CreateTensorWithDataAsOrtValue(
        minfo, st->input.data(), st->input.size() * sizeof(float),
        in_shape.data(), in_shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
        &tin);
    st->api->ReleaseMemoryInfo(minfo);
    if (bad) { if (error.empty()) error = "ort: input tensor failed"; failed = true; return false; }

    OrtValue* tout = nullptr;
    const char* ins[] = {st->input_name.c_str()};
    const char* outs[] = {st->output_name.c_str()};
    OrtStatus* status = nullptr;
    auto t0 = std::chrono::steady_clock::now();
    status = st->api->Run(st->session, nullptr, ins, &tin, 1, outs, 1, &tout);
    bench_ms_ += std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - t0).count();
    bench_n_++;
    st->api->ReleaseValue(tin);
    if (status) {
        const char* msg = st->api->GetErrorMessage(status);
        error = std::string("ort run: ") + (msg ? msg : "?");
        failed = true;
        return false;
    }

    OrtTensorTypeAndShapeInfo* oinfo = nullptr;
    st->api->GetTensorTypeAndShape(tout, &oinfo);
    size_t odims_n = 0;
    st->api->GetDimensionsCount(oinfo, &odims_n);
    std::vector<int64_t> odims(odims_n);
    st->api->GetDimensions(oinfo, odims.data(), odims_n);
    st->api->ReleaseTensorTypeAndShapeInfo(oinfo);
    int omw = odims.back(), omh = odims[odims.size() - 2];
    float* mask = nullptr;
    st->api->GetTensorMutableData(tout, (void**)&mask);
    // cache the mask for reuse between inference frames
    last_mask->assign(mask, mask + (size_t)omw * omh);
    *last_w = omw;
    *last_h = omh;

    return compose(rgb, out, mask, omw, omh, tout, st);
}

// shared composite: person over the chosen background, mask upsampled bilinear
bool SegProcessor::compose(const unsigned char* rgb,
                           std::vector<unsigned char>& out,
                           const float* mask, int omw, int omh,
                           void* tout, void* st_v) {
    auto* st = (OrtState*)st_v;
    std::vector<unsigned char> blurred;
    if (params_.mode == "blur") blur_rgb(rgb, w_, h_, blurred);
    std::vector<unsigned char> vidbg;
    bool have_vid = false;
    if (params_.mode == "video") {
        std::lock_guard<std::mutex> lk(bg_mu_);
        have_vid = bg_ready_;
        if (have_vid) vidbg = latest_bg_;
    }
    out.resize((size_t)w_ * h_ * 3);
    for (int y = 0; y < h_; ++y) {
        float my = (float)y / h_ * omh - 0.5f;
        for (int x = 0; x < w_; ++x) {
            float mx = (float)x / w_ * omw - 0.5f;
            float m = sample_mask(mask, omw, omh, mx, my);
            m = m < 0 ? 0 : (m > 1 ? 1 : m);
            size_t o = ((size_t)y * w_ + x) * 3;
            const unsigned char* person = rgb + o;
            unsigned char bgc[3];
            if (params_.mode == "blur") {
                bgc[0] = blurred[o]; bgc[1] = blurred[o + 1]; bgc[2] = blurred[o + 2];
            } else if (params_.mode == "image") {
                bgc[0] = bg_image_[o]; bgc[1] = bg_image_[o + 1]; bgc[2] = bg_image_[o + 2];
            } else if (params_.mode == "video") {
                if (have_vid) {
                    bgc[0] = vidbg[o]; bgc[1] = vidbg[o + 1]; bgc[2] = vidbg[o + 2];
                } else {
                    bgc[0] = params_.color[0]; bgc[1] = params_.color[1];
                    bgc[2] = params_.color[2];
                }
            } else if (params_.mode == "gradient") {
                float f = 1.0f - 0.8f * ((float)y / h_);
                bgc[0] = clamp255(params_.color[0] * f);
                bgc[1] = clamp255(params_.color[1] * f);
                bgc[2] = clamp255(params_.color[2] * f);
            } else {
                bgc[0] = params_.color[0]; bgc[1] = params_.color[1]; bgc[2] = params_.color[2];
            }
            for (int c = 0; c < 3; ++c)
                out[o + c] = clamp255(person[c] * m + bgc[c] * (1.f - m));
        }
    }
    if (tout) st->api->ReleaseValue((OrtValue*)tout);
    return true;
}

} // namespace seg

#else // !CC_BG
#include "seg.h"
namespace seg {
bool supported(const std::string&) { return false; }
SegProcessor::SegProcessor(Proc*, Proc*, Proc*, int, int, const std::string&,
                           const BgParams&, Proc*) {}
SegProcessor::~SegProcessor() {}
void SegProcessor::start() {}
void SegProcessor::stop() {}
bool SegProcessor::process_frame(const unsigned char*, std::vector<unsigned char>&,
                                  bool, std::vector<float>*, int*, int*) {
    return false;
}
void SegProcessor::run() {}
} // namespace seg
#endif
