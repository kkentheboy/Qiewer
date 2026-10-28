#include "thread_pool.h"

#include <stdexcept>

namespace fasticc {
namespace {

thread_local TaskPriority gTaskPriority = TaskPriority::Normal;
thread_local const ThreadPool* gCurrentThreadPool = nullptr;

std::size_t DefaultWorkerCount() {
    const unsigned int hardware = std::max(1u, std::thread::hardware_concurrency());
    if (hardware <= 2u) return 2u;
    return std::max<std::size_t>(2u, std::min<std::size_t>(8u, hardware - 2u));
}

}  // namespace

TaskPriority CurrentTaskPriority() noexcept {
    return gTaskPriority;
}

ScopedTaskPriority::ScopedTaskPriority(TaskPriority priority) noexcept
    : previous_(gTaskPriority) {
    gTaskPriority = priority;
}

ScopedTaskPriority::~ScopedTaskPriority() {
    gTaskPriority = previous_;
}

ThreadPool::ThreadPool(std::size_t workerCount) {
    if (workerCount == 0u) workerCount = DefaultWorkerCount();
    workerCount = std::max<std::size_t>(1u, workerCount);
    workers_.reserve(workerCount);
    try {
        for (std::size_t index = 0; index < workerCount; ++index) {
            workers_.emplace_back([this]() { WorkerLoop(); });
        }
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        condition_.notify_all();
        for (std::thread& worker : workers_) if (worker.joinable()) worker.join();
        throw;
    }
}

ThreadPool::~ThreadPool() {
    Shutdown(false);
}

void ThreadPool::Shutdown(bool discardPending) noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ && workers_.empty()) return;
        stopping_ = true;
        if (discardPending) {
            decltype(tasks_) empty;
            tasks_.swap(empty);
        }
    }
    condition_.notify_all();
    for (std::thread& worker : workers_) {
        if (worker.joinable()) worker.join();
    }
    workers_.clear();
}

void ThreadPool::DiscardPendingTasks() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    decltype(tasks_) empty;
    tasks_.swap(empty);
}

bool ThreadPool::IsCurrentWorker() const noexcept {
    return gCurrentThreadPool == this;
}

void ThreadPool::WorkerLoop() {
    struct ScopedWorkerRegistration {
        const ThreadPool* previous = nullptr;
        explicit ScopedWorkerRegistration(const ThreadPool* pool) noexcept
            : previous(gCurrentThreadPool) {
            gCurrentThreadPool = pool;
        }
        ~ScopedWorkerRegistration() {
            gCurrentThreadPool = previous;
        }
    } registration(this);
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait(lock, [this]() { return stopping_ || !tasks_.empty(); });
            if (stopping_ && tasks_.empty()) return;
            QueuedTask queued = tasks_.top();
            tasks_.pop();
            task = std::move(queued.task);
        }
        // Submit wraps every callable in packaged_task: user exceptions are
        // delivered through its future, rather than escaping the worker.
        task();
    }
}

ThreadPool& GlobalThreadPool() {
    static ThreadPool pool;
    return pool;
}

}  // namespace fasticc
