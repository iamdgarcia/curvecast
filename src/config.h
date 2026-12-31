// config.h — load/save + defaults + privacy (keys never leave the process).
#pragma once
#include <string>
#include "vendor/json.hpp"

using json = nlohmann::json;

namespace config {

extern const char* DEFAULTS_JSON;

json defaults();
json load(const std::string& path);              // merged over defaults
void save(const std::string& path, const json& cfg);
json merge(const json& base, const json& extra);

// Config safe for the UI: stream keys replaced by a has_key flag.
json public_view(const json& cfg);

// Merge start-request overrides. Key fields are tri-state:
// absent = keep stored, "" = clear, value = set.
void apply_overrides(json& cfg, const json& ov);

} // namespace config
