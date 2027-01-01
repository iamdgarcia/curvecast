// server.h
#pragma once
#include <string>
#include "vendor/json.hpp"
#include "engine.h"
#include "events.h"
#include "plugins.h"

using json = nlohmann::json;

int serve(const std::string& host, int port, const std::string& config_path,
          const std::string& base_dir, const std::string& static_dir,
          const std::string& plugins_dir, const std::string& runtime_dir,
          const std::string& ffmpeg,
          Session& session, PreviewSession& preview,
          PluginManager& plugins, EventBus& bus);
