#pragma once

// The worker pool (spec §6.2): a few threads for work that must not stall
// the main thread, such as loading a file. Jobs run in the order they were
// submitted, as threads come free. A job shares nothing mutable with the
// main thread: it works on its own data or on immutable snapshots, and
// hands its result back by posting to the main thread.

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace osmium {

class WorkerPool
{
public:
    // CPU count minus one (the main thread), at least one.
    static size_t defaultThreadCount();

    explicit WorkerPool(size_t threadCount = defaultThreadCount());
    // Jobs still waiting are dropped; running ones finish first.
    ~WorkerPool();

    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    // Callable from any thread.
    void submit(std::function<void()> job);

    size_t threadCount() const
    {
        return threads.size();
    }

private:
    void run();

    std::mutex mutex;
    std::condition_variable wake; // a job arrived, or it's time to stop
    std::deque<std::function<void()>> jobs;
    bool stopping = false;
    std::vector<std::thread> threads;
};

} // namespace osmium
