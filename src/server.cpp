// server.cpp — control panel: UI + API + HLS/recordings + SSE event bus.
#include "server.h"
#include "config.h"
#include "detect.h"
#include "pipeline.h"
#include "events.h"
#include "plugins.h"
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
    std::ostringstream ss; ss << f.rdbuf(); return ss.str();
}

const char* mime_of(const std::string& p) {
    if (p.size() >= 5 && p.substr(p.size()-5) == ".m3u8") return "application/vnd.apple.mpegurl";
    if (p.size() >= 3 && p.substr(p.size()-3) == ".ts")   return "video/mp2t";
    if (p.size() >= 4 && p.substr(p.size()-4) == ".mp4")  return "video/mp4";
    if (p.size() >= 5 && p.substr(p.size()-5) == ".html") return "text/html; charset=utf-8";
    if (p.size() >= 4 && p.substr(p.size()-4) == ".jpg")  return "image/jpeg";
    return "application/octet-stream";
}

struct AppState {
    json*          cfg;
    Session*       session;
    PreviewSession* preview;
    PluginManager* plugins;
    EventBus*      bus;
    std::string    config_path;
    std::string    base_dir;
    std::string    static_dir;
    std::string    runtime_dir;
};

void json_body(const httplib::Request&, httplib::Response& res, const json& j, int code=200) {
    res.status = code;
    res.set_content(j.dump(), "application/json");
}

void register_routes(httplib::Server& svr, AppState& st) {

    // ── Static UI ──────────────────────────────────────────────────────────
    svr.Get("/", [&](const httplib::Request&, httplib::Response& res) {
        std::string path = st.static_dir + "/index.html";
        if (fs::exists(path)) res.set_content(read_file(path), "text/html; charset=utf-8");
        else res.status = 404, res.set_content("index.html missing", "text/plain");
    });

    // ── State & scan ───────────────────────────────────────────────────────
    svr.Get("/api/state", [&](const httplib::Request&, httplib::Response& res) {
        json s; s["engine"] = st.session->status(); s["config"] = config::public_view(*st.cfg);
        json_body({}, res, s);
    });

    svr.Get("/api/scan", [&](const httplib::Request&, httplib::Response& res) {
        json_body({}, res, detect::scan_all());
    });

    svr.Get("/api/recordings", [&](const httplib::Request&, httplib::Response& res) {
        json recs = json::array();
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(st.base_dir+"/recordings", ec))
            if (e.path().extension() == ".mp4") {
                double mb = (double)fs::file_size(e.path(),ec)/1e6;
                recs.push_back({{"name",e.path().filename().string()},{"size_mb",std::round(mb*10)/10}});
            }
        json_body({}, res, {{"recordings", recs}});
    });

    // ── Stream controls ────────────────────────────────────────────────────
    svr.Get("/api/preview", [&](const httplib::Request&, httplib::Response& res) {
        json_body({}, res, {{"running", st.preview->running()}});
    });

    svr.Post("/api/start", [&](const httplib::Request& req, httplib::Response& res) {
        json body;
        try { body = json::parse(req.body); }
        catch (...) { json_body(req, res, {{"error","bad json"}}, 400); return; }
        config::apply_overrides(*st.cfg, body.value("config", json::object()));
        config::save(st.config_path, *st.cfg);
        st.plugins->write_config(*st.cfg);
        st.preview->stop();
        bool ok = st.session->start(*st.cfg);
        if (!ok) st.preview->start(*st.cfg);
        json s; s["engine"]=st.session->status(); s["config"]=config::public_view(*st.cfg);
        json_body(req, res, s, ok?200:409);
    });

    svr.Post("/api/stop", [&](const httplib::Request& req, httplib::Response& res) {
        st.session->stop();
        st.preview->start(*st.cfg);
        json s; s["engine"]=st.session->status(); s["config"]=config::public_view(*st.cfg);
        json_body(req, res, s);
    });

    // ── Live config patch (zoom/pan/overlay — no stream restart) ──────────
    svr.Patch("/api/config", [&](const httplib::Request& req, httplib::Response& res) {
        json patch;
        try { patch = json::parse(req.body); }
        catch (...) { json_body(req, res, {{"error","bad json"}}, 400); return; }
        // Merge patch into live config and persist.
        *st.cfg = config::merge(*st.cfg, patch);
        config::save(st.config_path, *st.cfg);
        st.plugins->write_config(*st.cfg);
        // Restart preview with new params (sub-second).
        if (!st.session->running()) {
            st.preview->stop();
            st.preview->start(*st.cfg);
        }
        json s; s["engine"]=st.session->status(); s["config"]=config::public_view(*st.cfg);
        json_body(req, res, s);
    });

    // ── Plugin management ─────────────────────────────────────────────────
    svr.Get("/api/plugins", [&](const httplib::Request&, httplib::Response& res) {
        json_body({}, res, {{"plugins", st.plugins->list_json()}});
    });

    svr.Post("/api/plugins/:id/enable", [&](const httplib::Request& req, httplib::Response& res) {
        std::string id = req.path_params.at("id");
        bool ok = st.plugins->set_enabled(id, true, *st.cfg);
        json_body(req, res, {{"ok", ok}, {"plugins", st.plugins->list_json()}}, ok?200:404);
    });

    svr.Post("/api/plugins/:id/disable", [&](const httplib::Request& req, httplib::Response& res) {
        std::string id = req.path_params.at("id");
        bool ok = st.plugins->set_enabled(id, false, *st.cfg);
        json_body(req, res, {{"ok", ok}, {"plugins", st.plugins->list_json()}}, ok?200:404);
    });

    // ── SSE event stream ──────────────────────────────────────────────────
    svr.Get("/api/events", [&](const httplib::Request&, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        auto sub = st.bus->subscribe();
        res.set_chunked_content_provider("text/event-stream",
            [sub, &bus = *st.bus](size_t, httplib::DataSink& sink) -> bool {
                if (sub->dead) return false;
                // Wait up to 20s; send a keepalive comment if idle.
                std::unique_lock<std::mutex> lk(sub->mu);
                bool got = sub->cv.wait_for(lk, std::chrono::seconds(20),
                    [&]{ return !sub->q.empty() || sub->dead.load(); });
                if (sub->dead) return false;
                if (!got) {
                    // Keepalive
                    std::string ka = ": keepalive\n\n";
                    return sink.write(ka.c_str(), ka.size());
                }
                while (!sub->q.empty()) {
                    std::string ev = "data: " + sub->q.front() + "\n\n";
                    sub->q.pop_front();
                    if (!sink.write(ev.c_str(), ev.size())) return false;
                }
                return true;
            },
            [sub, &bus = *st.bus](bool) { bus.unsubscribe(sub); }
        );
    });

    // ── Frame snapshot for plugins / UI ──────────────────────────────────
    svr.Get("/api/frame", [&](const httplib::Request&, httplib::Response& res) {
        std::string path = st.runtime_dir + "/frame.jpg";
        if (!fs::exists(path)) { res.status = 404; return; }
        res.set_content(read_file(path), "image/jpeg");
    });

    // ── Local preview + recordings ─────────────────────────────────────────
    auto serve_from = [&st](const std::string& subdir) {
        return [&st, subdir](const httplib::Request& req, httplib::Response& res) {
            std::string name = fs::path(req.path).filename().string();
            if (name.empty() || name[0] == '.') { res.status=404; return; }
            std::string path = st.base_dir+"/"+subdir+"/"+name;
            if (!fs::exists(path)) { res.status=404; return; }
            res.set_content(read_file(path), mime_of(path));
        };
    };
    svr.Get(R"(/live/([^\s]+))",       serve_from("live"));
    svr.Get(R"(/recordings/([^\s]+))", serve_from("recordings"));
}

} // namespace

int serve(const std::string& host, int port, const std::string& config_path,
          const std::string& base_dir, const std::string& static_dir,
          const std::string& plugins_dir, const std::string& runtime_dir,
          const std::string& ffmpeg,
          Session& session, PreviewSession& preview,
          PluginManager& plugins, EventBus& bus) {

    static json cfg = config::load(config_path);
    AppState st{&cfg, &session, &preview, &plugins, &bus,
                config_path, base_dir, static_dir, runtime_dir};

    // Tail the plugin event file and broadcast via SSE.
    std::thread tail_thread([&bus, runtime_dir]{
        bus.tail_file(runtime_dir + "/events.jsonl");
    });
    tail_thread.detach();

    httplib::Server svr;
    svr.set_exception_handler([](const httplib::Request&, httplib::Response& res,
                                 std::exception_ptr){
        res.status=500; res.set_content("{\"error\":\"internal\"}", "application/json");
    });
    register_routes(svr, st);

    preview.start(cfg);
    plugins.write_config(cfg);

    std::printf("CurveCast panel: http://%s:%d\n", host.c_str(), port);
    if (!svr.listen(host, port)) {
        std::fprintf(stderr, "could not bind %s:%d\n", host.c_str(), port);
        return 1;
    }
    session.stop(); preview.stop(); plugins.stop_all(); bus.shutdown();
    return 0;
}
