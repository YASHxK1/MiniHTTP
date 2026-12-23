#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

/// Fixed-size thread pool with a shared FIFO task queue.
///
/// Workers are created in the constructor and joined on destruction (RAII).
/// `shutdown()` stops new submissions and lets workers drain the queue
/// before exiting, which gives graceful request draining for the server.
class ThreadPool {
public:
    using Task = std::function<void()>;

    /// Creates `worker_count` worker threads.
    /// @throws std::invalid_argument if worker_count == 0.
    explicit ThreadPool(std::size_t worker_count);

    /// Signals shutdown and joins all workers. Drains pending tasks.
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    /// Enqueues a task. Safe to call from any thread.
    /// @throws std::runtime_error if the pool has been shut down.
    void submit(Task task);

    /// Stops accepting new tasks and joins workers once the queue is drained.
    /// Idempotent; safe to call from any thread.
    void shutdown();

    std::size_t worker_count() const { return workers_.size(); }

private:
    void worker_loop();

    std::vector<std::thread> workers_;
    std::queue<Task> tasks_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;  // guarded by mutex_
};
