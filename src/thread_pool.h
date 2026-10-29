#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace fasticc {

enum class TaskPriority : std::uint8_t {
    Interactive = 0,
    Normal = 1,
    Background = 2
};

TaskPriority CurrentTaskPriority() noexcept;

class ScopedTaskPriority {
public:
    explicit ScopedTaskPriority(TaskPriority priority) noexcept;
    ~ScopedTaskPriority();
    ScopedTaskPriority(const ScopedTaskPriority&) = delete;
    ScopedTaskPriority& operator=(const ScopedTaskPriority&) = delete;
private:
    TaskPriority previous_;
};

class ThreadPool {
public:
    explicit ThreadPool(std::size_t workerCount = 0);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    std::size_t WorkerCount() const noexcept { return workers_.size(); }
    void DiscardPendingTasks() noexcept;
    void Shutdown(bool discardPending = true) noexcept;
    bool IsCurrentWorker() const noexcept;

    template <typename Fn>
    auto Submit(Fn&& fn, TaskPriority priority = CurrentTaskPriority())
        -> std::future<typename std::invoke_result_t<Fn>> {
        using Result = typename std::invoke_result_t<Fn>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(fn));
        std::future<Result> future = task->get_future();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) throw std::runtime_error("thread pool is stopping");
            QueuedTask queued;
            queued.priority = priority;
            queued.sequence = sequence_++;
            queued.task = [task]() { (*task)(); };
            tasks_.push(std::move(queued));
        }
        condition_.notify_one();
        return future;
    }

private:
    struct QueuedTask {
        TaskPriority priority = TaskPriority::Normal;
        std::uint64_t sequence = 0;
        std::function<void()> task;
    };
    struct TaskCompare {
        bool operator()(const QueuedTask& left, const QueuedTask& right) const noexcept {
            if (left.priority != right.priority) {
                return static_cast<unsigned int>(left.priority) >
                    static_cast<unsigned int>(right.priority);
            }
            return left.sequence > right.sequence;
        }
    };

    void WorkerLoop();

    std::mutex mutex_;
    std::condition_variable condition_;
    std::priority_queue<QueuedTask, std::vector<QueuedTask>, TaskCompare> tasks_;
    std::vector<std::thread> workers_;
    std::uint64_t sequence_ = 0;
    bool stopping_ = false;
};

ThreadPool& GlobalThreadPool();

// Keep the submitted callable and every reference it captures alive until all
// accepted tasks have completed, even if submission or a task fails.
inline void JoinSubmittedTasks(
    std::vector<std::future<void>>& futures,
    std::exception_ptr submitException = nullptr) {
    std::exception_ptr taskException;
    for (auto& future : futures) {
        try {
            future.get();
        } catch (...) {
            if (!taskException) taskException = std::current_exception();
        }
    }
    if (submitException) std::rethrow_exception(submitException);
    if (taskException) std::rethrow_exception(taskException);
}

// Synchronously submits indexed work through a caller-supplied execution
// adapter. The adapter keeps this helper usable by existing bounded executors
// without introducing another scheduler or owner.
template <typename SubmitFn, typename Fn>
void SubmitBatchAndJoin(std::size_t taskCount, SubmitFn&& submit, Fn&& fn) {
    std::vector<std::future<void>> futures;
    futures.reserve(taskCount);
    std::exception_ptr submitException;
    try {
        for (std::size_t index = 0; index < taskCount; ++index) {
            futures.emplace_back(submit([index, &fn]() { fn(index); }));
        }
    } catch (...) {
        submitException = std::current_exception();
    }
    JoinSubmittedTasks(futures, submitException);
}

// Synchronous bounded parallel-for built on the shared process-wide pool.
// The caller normally runs on a module worker, not a pool thread; nested image
// kernels therefore reuse a bounded native-thread set instead of oversubscribing.
template <typename Fn>
bool ParallelFor(
    std::size_t begin,
    std::size_t end,
    std::size_t minimumChunk,
    Fn&& fn,
    const std::function<bool()>& shouldCancel = {},
    TaskPriority priority = CurrentTaskPriority(),
    ThreadPool* customPool = nullptr) {
    if (end <= begin) return true;
    if (shouldCancel && shouldCancel()) return false;
    minimumChunk = std::max<std::size_t>(1u, minimumChunk);
    const std::size_t total = end - begin;
    ThreadPool& pool = customPool ? *customPool : GlobalThreadPool();

    // A worker must never submit synchronous child work to the same saturated
    // pool and then wait for it. Keep the same chunk/cancel semantics locally.
    if (pool.IsCurrentWorker()) {
        for (std::size_t first = begin; first < end; first += minimumChunk) {
            if (shouldCancel && shouldCancel()) return false;
            const std::size_t last = std::min(end, first + minimumChunk);
            fn(first, last);
        }
        return !(shouldCancel && shouldCancel());
    }

    const std::size_t workerCount = std::max<std::size_t>(1u, pool.WorkerCount());
    const std::size_t useful = std::max<std::size_t>(1u, (total + minimumChunk - 1u) / minimumChunk);
    const std::size_t taskCount = std::min(workerCount, useful);
    if (taskCount <= 1u) {
        if (shouldCancel && shouldCancel()) return false;
        fn(begin, end);
        return !(shouldCancel && shouldCancel());
    }

    const std::size_t chunk = (total + taskCount - 1u) / taskCount;
    std::vector<std::future<void>> futures;
    futures.reserve(taskCount);
    std::exception_ptr submitException;
    try {
        for (std::size_t task = 0; task < taskCount; ++task) {
            if (shouldCancel && shouldCancel()) break;
            const std::size_t first = begin + task * chunk;
            const std::size_t last = std::min(end, first + chunk);
            if (first >= last) break;
            futures.emplace_back(pool.Submit([first, last, &fn, &shouldCancel]() {
                if (shouldCancel && shouldCancel()) return;
                fn(first, last);
            }, priority));
        }
    } catch (...) {
        submitException = std::current_exception();
    }

    // Every submitted task is joined before a captured reference can leave scope,
    // even when submit/task execution throws.
    JoinSubmittedTasks(futures, submitException);
    return !(shouldCancel && shouldCancel());
}

}  // namespace fasticc
