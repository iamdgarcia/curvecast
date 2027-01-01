// events.h — thread-safe SSE event bus.
// Plugins and engine threads push JSON strings; SSE clients receive them.
#pragma once
#include <deque>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <string>
#include <vector>
#include <atomic>

class EventBus {
public:
    // Push an event (JSON string) to all live SSE subscribers.
    void publish(const std::string& event_json);

    // Block until the next event arrives (or timeout_ms elapses).
    // Returns the event, or "" on timeout/shutdown.
    std::string wait_next(int timeout_ms = 5000);

    // Each SSE connection calls subscribe() to get its own token,
    // then calls next() in a loop, then unsubscribe().
    struct Sub {
        std::deque<std::string> q;
        std::mutex mu;
        std::condition_variable cv;
        std::atomic<bool> dead{false};
    };
    std::shared_ptr<Sub> subscribe();
    void unsubscribe(std::shared_ptr<Sub>);

    // Tail a JSONL file and publish new lines. Run in its own thread.
    void tail_file(const std::string& path);

    void shutdown() { dead_ = true; cv_.notify_all(); }

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::atomic<bool> dead_{false};
    std::vector<std::weak_ptr<Sub>> subs_;
};
