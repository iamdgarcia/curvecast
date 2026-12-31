// seg.h — native background removal (onnxruntime, vendored model).
// Camera RGB frames in, person-over-background frames out. Built when CC_BG
// is defined; without it, engine refuses bg modes with an honest message.
#pragma once
#include <atomic>
#include <string>
#include <thread>
#include "proc.h"

namespace seg {

struct BgParams {
    std::string mode;              // blur | color | gradient | image
    unsigned char color[3] = {26, 34, 51};
    std::string image_path;        // image mode: file on disk (loaded once)
};

// True when this binary can do background removal (built with CC_BG and the
// model file exists). Engine calls this before promising anything.
bool supported(const std::string& model_path);

// Threads: reads raw RGB from the capture ffmpeg stdout, runs the
// segmentation model, composites the chosen background and writes the result
// to the encoder stdin (and to the virtual-camera ffmpeg when set).
class SegProcessor {
public:
    SegProcessor(Proc* capture, Proc* encoder_sink, Proc* virtual_sink,
                 int width, int height, const std::string& model_path,
                 const BgParams& params);
    ~SegProcessor();
    void start();
    void stop();                   // also terminates the capture proc
    std::string error;             // first failure, if any
    std::atomic<bool> failed{false};

private:
    void run();
    // one frame in, composited frame into 'out'; false = fatal (sets error)
    bool process_frame(const unsigned char* rgb, std::vector<unsigned char>& out);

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
};

} // namespace seg
