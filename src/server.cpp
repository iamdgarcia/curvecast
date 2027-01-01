// server.cpp — same routes and privacy contract as the python/ v0.1 panel.
#include "server.h"
#include "config.h"
#include "detect.h"
#include "pipeline.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include "vendor/httplib.h"

namespace fs = std::filesystem;

namespace {

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const char* mime_of(const std::string& p) {
    if (p.size() >= 5 && p.substr(p.size() - 5) == ".m3u8")
        return "application/vnd.apple.mpegurl";
    if (p.size() >= 3 && p.substr(p.size() - 3) == ".ts")
        return "video/mp2t";
    if (p.size() >= 4 && p.substr(p.size() - 4) == ".mp4")
        return "video/mp4";
    if (p.size() >= 5 && p.substr(p.size() - 5) == ".html")
        return "text/html; charset=utf-8";
    return "application/octet-stream";
}

struct AppState {
    json* cfg;
    Session* session;
    PreviewSession* preview;
    std::string config_path;
    std::string base_dir;
    std::string static_dir;
};

void json_body(const httplib::Request&, httplib::Response& res, const json& j,
               int code = 200) {
    res.status = code;
    res.set_content(j.dump(), "application/json");
}

void register_routes(httplib::Server& svr, AppState& st) {
    svr.Get("/", [&](const httplib::Request&, httplib::Response& res) {
        std::string path = st.static_dir + "/index.html";
        if (fs::exists(path))
            res.set_content(read_file(path), "text/html; charset=utf-8");
        else
            res.status = 404, res.set_content("index.html missing", "text/plain");
    });

    svr.Get("/api/state", [&](const httplib::Request&, httplib::Response& res) {
        json s;
        s["engine"] = st.session->status();
        s["config"] = config::public_view(*st.cfg);
        json_body({}, res, s);
    });

    svr.Get("/api/scan", [&](const httplib::Request&, httplib::Response& res) {
        json_body({}, res, detect::scan_all());
    });

    svr.Get("/api/recordings", [&](const httplib::Request&, httplib::Response& res) {
        json recs = json::array();
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(st.base_dir + "/recordings", ec))
            if (e.path().extension() == ".mp4") {
                double mb = (double)fs::file_size(e.path(), ec) / 1e6;
                recs.push_back({{"name", e.path().filename().string()},
                                {"size_mb", std::round(mb * 10) / 10}});
            }
        json_body({}, res, {{"recordings", recs}});
    });

    // local preview + recordings download (whitelisted subdirs only)
    auto serve_from = [&st](const std::string& subdir) {
        return [&st, subdir](const httplib::Request& req, httplib::Response& res) {
            std::string name = fs::path(req.path).filename().string();
            if (name.empty() || name[0] == '.') { res.status = 404; return; }
            std::string path = st.base_dir + "/" + subdir + "/" + name;
            if (!fs::exists(path)) { res.status = 404; return; }
            res.set_content(read_file(path), mime_of(path));
        };
    };
    svr.Get(R"(/live/([^\s]+))", serve_from("live"));
    svr.Get(R"(/recordings/([^\s]+))", serve_from("recordings"));

    svr.Get("/api/preview", [&](const httplib::Request&, httplib::Response& res) {
        json_body({}, res, {{"running", st.preview->running()}});
    });

    svr.Post("/api/start", [&](const httplib::Request& req, httplib::Response& res) {
        json body;
        try { body = json::parse(req.body); }
        catch (const json::exception&) { json_body(req, res, {{"error", "bad json"}}, 400); return; }
        config::apply_overrides(*st.cfg, body.value("config", json::object()));
        config::save(st.config_path, *st.cfg);
        st.preview->stop();   // free the camera device before the encoder grabs it
        bool ok = st.session->start(*st.cfg);
        if (!ok) st.preview->start(*st.cfg);  // restore preview if start failed
        json s;
        s["engine"] = st.session->status();
        s["config"] = config::public_view(*st.cfg);
        json_body(req, res, s, ok ? 200 : 409);
    });

    svr.Post("/api/stop", [&](const httplib::Request& req, httplib::Response& res) {
        st.session->stop();
        st.preview->start(*st.cfg);  // restore preview after stream ends
        json s;
        s["engine"] = st.session->status();
        s["config"] = config::public_view(*st.cfg);
        json_body(req, res, s);
    });
}

} // namespace

int serve(const std::string& host, int port, const std::string& config_path,
          const std::string& base_dir, const std::string& static_dir,
          const std::string& ffmpeg, Session& session, PreviewSession& preview) {
    static json cfg = config::load(config_path);
    AppState st{&cfg, &session, &preview, config_path, base_dir, static_dir};
    httplib::Server svr;
    register_routes(svr, st);
    svr.set_exception_handler([](const httplib::Request&, httplib::Response& res,
                                 std::exception_ptr) {
        res.status = 500;
        res.set_content("{\"error\":\"internal\"}", "application/json");
    });
    // Start always-on preview before accepting connections
    preview.start(cfg);
    std::printf("CurveCast panel: http://%s:%d\n", host.c_str(), port);
    if (!svr.listen(host, port)) {
        std::fprintf(stderr, "could not bind %s:%d\n", host.c_str(), port);
        return 1;
    }
    session.stop();  // panel shutting down: never leave an encoder behind
    preview.stop();
    return 0;
}
