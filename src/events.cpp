// events.cpp
#include "events.h"
#include <chrono>
#include <fstream>
#include <thread>
#include <filesystem>

void EventBus::publish(const std::string& ev) {
    std::lock_guard<std::mutex> lk(mu_);
    // Deliver to every live subscriber.
    for (auto& wp : subs_) {
        if (auto sp = wp.lock()) {
            std::lock_guard<std::mutex> slk(sp->mu);
            sp->q.push_back(ev);
            if (sp->q.size() > 200) sp->q.pop_front(); // cap backlog
            sp->cv.notify_one();
        }
    }
    // Prune dead weak_ptrs occasionally.
    if (subs_.size() > 32) {
        subs_.erase(std::remove_if(subs_.begin(), subs_.end(),
            [](const std::weak_ptr<Sub>& w){ return w.expired(); }),
            subs_.end());
    }
}

std::shared_ptr<EventBus::Sub> EventBus::subscribe() {
    auto sp = std::make_shared<Sub>();
    std::lock_guard<std::mutex> lk(mu_);
    subs_.push_back(sp);
    return sp;
}

void EventBus::unsubscribe(std::shared_ptr<Sub> sub) {
    sub->dead = true;
    sub->cv.notify_all();
}

void EventBus::tail_file(const std::string& path) {
    // Wait for the file to appear, then stream new lines.
    while (!dead_) {
        std::ifstream f(path);
        if (!f) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
        // Seek to end before tailing.
        f.seekg(0, std::ios::end);
        std::string line;
        while (!dead_) {
            if (std::getline(f, line)) {
                if (!line.empty()) publish(line);
            } else {
                f.clear();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }
}
