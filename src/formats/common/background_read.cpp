// SPDX-License-Identifier: GPL-3.0-or-later

#include "formats/common/background_read.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <thread>

namespace sh {

namespace {

// A map's area files parse side by side: its collision, its cells and its model library.
constexpr unsigned kMaxWorkers = 3;

class Workers {
public:
    void post(std::function<void()> work) {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(std::move(work));
        const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
        // A thread more only while the waiting work outnumbers the idle threads.
        if (threads_ < std::min(kMaxWorkers, cores - 1) && queue_.size() > threads_ - busy_) {
            ++threads_;
            std::thread([this] { loop(); }).detach();
        }
        wake_.notify_one();
    }

private:
    void loop() {
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [this] { return !queue_.empty(); });
                work = std::move(queue_.front());
                queue_.pop_front();
                ++busy_;
            }
            work();
            std::lock_guard<std::mutex> lock(mutex_);
            --busy_;
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;
    unsigned threads_ = 0;
    unsigned busy_ = 0;
};

Workers& workers() {
    static Workers* w = new Workers;  // never destroyed: its threads wait on it until the process ends
    return *w;
}

}  // namespace

void run_in_background(std::function<void()> work) { workers().post(std::move(work)); }

std::optional<std::vector<std::uint8_t>> read_whole_file(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return std::nullopt;
    std::vector<std::uint8_t> bytes;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        if (const long size = std::ftell(f); size > 0) bytes.reserve(static_cast<std::size_t>(size));
        std::rewind(f);
    }
    std::uint8_t chunk[65536];
    std::size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0) bytes.insert(bytes.end(), chunk, chunk + n);
    std::fclose(f);
    return bytes;
}

}  // namespace sh
