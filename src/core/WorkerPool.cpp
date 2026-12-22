#include "core/WorkerPool.h"

#include <algorithm>

namespace osmium {

size_t WorkerPool::defaultThreadCount()
{
    // hardware_concurrency() may return 0 if it can't tell.
    unsigned cpus = std::thread::hardware_concurrency();
    return std::max<size_t>(1, cpus > 1 ? cpus - 1 : 1);
}

WorkerPool::WorkerPool(size_t threadCount)
{
    threads.reserve(threadCount);
    for (size_t i = 0; i < threadCount; ++i)
    {
        threads.emplace_back([this] { run(); });
    }
}

WorkerPool::~WorkerPool()
{
    {
        std::lock_guard lock(mutex);
        stopping = true;
        jobs.clear();
    }
    wake.notify_all();
    for (std::thread& thread : threads)
    {
        thread.join();
    }
}

void WorkerPool::submit(std::function<void()> job)
{
    {
        std::lock_guard lock(mutex);
        jobs.push_back(std::move(job));
    }
    wake.notify_one();
}

void WorkerPool::run()
{
    while (true)
    {
        std::function<void()> job;
        {
            std::unique_lock lock(mutex);
            wake.wait(lock, [this] { return stopping || !jobs.empty(); });
            if (stopping)
            {
                return;
            }
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        job(); // outside the lock, so other threads can take jobs meanwhile
    }
}

} // namespace osmium
