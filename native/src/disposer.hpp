#pragma once
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace sg {
// Old recognizers may still be referenced by an audio callback after a settings
// update. Keep ownership here so their thread joins never run on that callback.
template<class T> class Disposer {
    std::mutex lock_;
    std::condition_variable signal_;
    std::vector<std::shared_ptr<T>> waiting_;
    bool stopping_ = false;
    std::thread thread_;
    void run()
    {
        std::unique_lock<std::mutex> lock(lock_);
        for (;;) {
            signal_.wait_for(lock, std::chrono::milliseconds(25));
            std::vector<std::shared_ptr<T>> ready;
            for (auto item = waiting_.begin(); item != waiting_.end();) {
                if (item->use_count() == 1) { ready.push_back(std::move(*item)); item = waiting_.erase(item); }
                else ++item;
            }
            bool done = stopping_ && waiting_.empty();
            lock.unlock();
            ready.clear();
            if (done) return;
            lock.lock();
        }
    }
public:
    Disposer() : thread_([this] { run(); }) {}
    void retire(std::shared_ptr<T> value)
    {
        if (!value) return;
        { std::lock_guard<std::mutex> guard(lock_); waiting_.push_back(std::move(value)); }
        signal_.notify_one();
    }
    ~Disposer()
    {
        { std::lock_guard<std::mutex> guard(lock_); stopping_ = true; }
        signal_.notify_one();
        thread_.join();
    }
};
} // namespace sg
