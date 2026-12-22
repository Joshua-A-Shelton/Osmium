#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/WorkerPool.h"

#include <atomic>
#include <condition_variable>
#include <mutex>

TEST_CASE("worker pool: runs every job, on threads other than the caller's")
{
    std::atomic<int> done = 0;
    std::atomic<bool> ranHere = false;
    std::thread::id caller = std::this_thread::get_id();
    std::mutex mutex;
    std::condition_variable finished;
    {
        osmium::WorkerPool pool(3);
        CHECK(pool.threadCount() == 3);
        for (int i = 0; i < 1000; ++i)
        {
            pool.submit([&] {
                if (std::this_thread::get_id() == caller)
                {
                    ranHere = true;
                }
                if (++done == 1000)
                {
                    std::lock_guard lock(mutex);
                    finished.notify_one();
                }
            });
        }
        std::unique_lock lock(mutex);
        finished.wait(lock, [&] { return done == 1000; });
    }
    CHECK(done == 1000);
    CHECK_FALSE(ranHere);
}
