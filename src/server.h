// server.h — stdlib-equivalent control panel on cpp-httplib (vendored).
#pragma once
#include <string>
#include "vendor/json.hpp"
#include "engine.h"

using json = nlohmann::json;

// Serves UI + API + local HLS preview + recordings, then blocks forever.
// Stream keys never leave the process: the API only exposes has_key flags.
int serve(const std::string& host, int port, const std::string& config_path,
          const std::string& base_dir, const std::string& static_dir,
          const std::string& ffmpeg, Session& session, PreviewSession& preview);
