#include "thread_pool.h"

#include <algorithm>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#pragma comment(lib, "ole32.lib")
#endif

namespace fasticc {
namespace {

thread_local TaskPriority gTaskPriority = TaskPriority::Normal;
thread_local const ThreadPool* gCurrentThreadPool = nullptr;

std::size_t DefaultWorkerCount() {
    const unsigned int hardware = std::max(1u, std::thread::hardware_concurrency());
    if (hardware <= 2u) return 2u;
    return std::clamp<std::size_t>(static_cast<std::size_t>(hardware - 2u), 2u, 16u);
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
#ifdef _WIN32
    // Hold COM MTA for the entire lifetime of each pool worker thread so
    // hot-path parallel ICC / WIC tasks avoid per-chunk CoInitializeEx churn.
    struct ScopedWorkerComMta {
        HRESULT hr = E_FAIL;
        ScopedWorkerComMta() noexcept {
            hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        }
        ~ScopedWorkerComMta() noexcept {
            if (SUCCEEDED(hr)) CoUninitialize();
        }
    } comMta;
#endif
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
