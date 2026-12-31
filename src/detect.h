// detect.h — hardware discovery: V4L2 cameras, PulseAudio sources, X screen.
#pragma once
#include <string>
#include "vendor/json.hpp"

using json = nlohmann::json;

namespace detect {

json list_cameras();   // [{"device": "/dev/video0", "formats": [...]}]
json list_audio();     // [{"device": name, "monitor": bool}]
json screen_geometry();// {"width": w, "height": h} or null
json scan_all();       // {cameras, audio, screen}

} // namespace detect
