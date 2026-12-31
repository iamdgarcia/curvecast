// seg.h — native background removal (onnxruntime, vendored model).
// Camera RGB frames in, person-over-background frames out. Built when CC_BG
// is defined; without it, engine refuses bg modes with an honest message.
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "proc.h"

namespace seg {

struct BgParams {
    std::string mode;              // blur | color | gradient | image | video | key
    unsigned char color[3] = {26, 34, 51};
    unsigned char key[3] = {0, 177, 64};   // chroma key (physical green screen)
    int key_tol = 60;              // chroma key tolerance (0-255 color distance)
    std::string image_path;        // image mode: JPG/PNG/PPM on disk
    int every_n = 1;               // run inference every N frames (mask reuse)
};

// True when this binary can do background removal (built with CC_BG and the
// model file exists). Engine calls this before promising anything. The chroma
// key mode ("key") needs neither the model nor onnxruntime.
bool supported(const std::string& model_path);

// Threads: reads raw RGB from the capture ffmpeg stdout, runs the
// segmentation model, composites the chosen background and writes the result
// to the encoder stdin (and to the virtual-camera ffmpeg when set).
class SegProcessor {
public:
    // bg_proc: optional ffmpeg decoding a looping background video to raw
    // RGB (mode "video"). Owned and terminated by the caller.
    SegProcessor(Proc* capture, Proc* encoder_sink, Proc* virtual_sink,
                 int width, int height, const std::string& model_path,
                 const BgParams& params, Proc* bg_proc = nullptr);
    ~SegProcessor();
    void start();
    void stop();                   // also terminates the capture proc
    std::string error;             // first failure, if any
    std::atomic<bool> failed{false};

private:
    void run();
    void bg_reader_loop();
    // one frame in, composited frame into 'out'; false = fatal (sets error)
    bool process_frame(const unsigned char* rgb, std::vector<unsigned char>& out,
                       bool infer, std::vector<float>* last_mask,
                       int* last_w, int* last_h);
    bool compose(const unsigned char* rgb, std::vector<unsigned char>& out,
                 const float* mask, int omw, int omh,
                 void* tout = nullptr, void* st_v = nullptr);

    Proc* capture_;
    Proc* encoder_sink_;
    Proc* virtual_sink_;
    int w_, h_;
    std::string model_path_;
    BgParams params_;
    std::vector<unsigned char> bg_image_;   // RGB, w_*h_ when mode==image
    std::thread thread_;
    std::atomic<bool> stop_{false};
    void* state_ = nullptr;        // OrtState*, kept opaque for the header
    Proc* bg_proc_ = nullptr;      // background video decoder (mode video)
    std::thread bg_thread_;
    std::vector<unsigned char> latest_bg_;   // latest decoded bg frame (RGB)
    std::mutex bg_mu_;
    bool bg_ready_ = false;
    double bench_ms_ = 0;
    int bench_n_ = 0;
};

} // namespace seg
