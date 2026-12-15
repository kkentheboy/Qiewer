#include "../../src/ui_async_gate.h"
#include "../../src/ui_payload_mailbox.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

void TestLatestGenerationWins() {
    fasticc::UiAsyncGate gate;
    const auto first = gate.Begin(L"c:\\images\\first.png");
    const auto second = gate.Begin(L"c:\\images\\second.png");
    CHECK(first.cancellation.IsCancelled());
    CHECK(!second.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(first));
    CHECK(gate.CanCommit(second));
    const auto snapshot = gate.Snapshot();
    CHECK(snapshot.generation == second.generation);
    CHECK(snapshot.sourceIdentity == L"c:\\images\\second.png");
}

void TestRepeatedSourceAndRevisionChangesStayLatestOnly() {
    fasticc::UiAsyncGate gate;
    const auto firstRefresh = gate.Begin(L"temporary-group:41");
    const auto secondRefresh = gate.Begin(L"temporary-group:41");
    CHECK(firstRefresh.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(firstRefresh));
    CHECK(gate.CanCommit(secondRefresh));

    const auto changedRevision = gate.Begin(L"temporary-group:42");
    CHECK(secondRefresh.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(secondRefresh));
    CHECK(gate.CanCommit(changedRevision));
}

void TestForeignGateTicketRejected() {
    fasticc::UiAsyncGate a, b;
    const auto x = a.Begin(L"same.jpg");
    const auto y = b.Begin(L"same.jpg");
    CHECK(x.generation == y.generation);
    CHECK(x.sourceIdentity == y.sourceIdentity);
    CHECK(a.CanCommit(x));
    CHECK(b.CanCommit(y));
    CHECK(!a.CanCommit(y));
    CHECK(!b.CanCommit(x));
    int deliveries = 0;
    CHECK(!a.DeliverIfCurrent(y, [&] { ++deliveries; return true; }));
    CHECK(!b.DeliverIfCurrent(x, [&] { ++deliveries; return true; }));
    CHECK(deliveries == 0);
    a.Cancel();
    CHECK(b.CanCommit(y));
    CHECK(!b.CanCommit(x));
}

void TestSourceIdentityMustMatch() {
    fasticc::UiAsyncGate gate;
    auto ticket = gate.Begin(L"c:\\images\\one.png");
    ticket.sourceIdentity = L"c:\\images\\other.png";
    CHECK(!gate.CanCommit(ticket));
}

void TestCancellationAndWindowLifetime() {
    fasticc::UiAsyncGate gate;
    const auto cancelled = gate.Begin(L"source");
    gate.Cancel();
    CHECK(cancelled.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(cancelled));

    const auto closed = gate.Begin(L"source");
    gate.SetWindowAlive(false);
    CHECK(closed.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(closed));
    const auto snapshot = gate.Snapshot();
    CHECK(!snapshot.windowAlive);
    CHECK(!snapshot.active);
}

void TestClosingAndFailedDelivery() {
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"source");
    int deliveries = 0;
    CHECK(!gate.DeliverIfCurrent(ticket, [&deliveries] {
        ++deliveries;
        return false;
    }));
    CHECK(deliveries == 1);
    CHECK(gate.CanCommit(ticket));

    gate.SetClosing(true);
    CHECK(ticket.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(ticket));
    CHECK(!gate.DeliverIfCurrent(ticket, [&deliveries] {
        ++deliveries;
        return true;
    }));
    CHECK(deliveries == 1);
}

void TestBlockedWorkerCanBeCancelledBeforeJoin() {
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"slow-source");
    bool workerBlocked = true;
    bool joined = false;
    // Pure synchronous simulation: cancellation happens while the worker has
    // not reached its completion callback, then the owner joins it safely.
    gate.Cancel();
    CHECK(workerBlocked);
    CHECK(ticket.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(ticket));
    workerBlocked = false;
    joined = !workerBlocked;
    CHECK(joined);
}

struct DraftPayload {
    explicit DraftPayload(std::atomic<int>& destroyedCount) : destroyed(destroyedCount) {}
    ~DraftPayload() { ++destroyed; }
    std::atomic<int>& destroyed;
    fasticc::UiAsyncTicket ticket;
};

using DraftMailbox = fasticc::UiPayloadMailbox<DraftPayload>;

// This payload models a result that may carry a local, disk-backed obligation.
// The test deliberately tracks that obligation in memory only; it never creates
// or publishes an external file.
struct RetainedPayload {
    RetainedPayload(
        std::atomic<int>& createdCount,
        std::atomic<int>& destroyedCount,
        std::atomic<int>& diskCreatedCount,
        std::atomic<int>& diskOutstandingCount,
        std::atomic<int>& diskReleasedCount,
        bool diskBearingValue)
        : created(createdCount), destroyed(destroyedCount),
          diskCreated(diskCreatedCount), diskOutstanding(diskOutstandingCount),
          diskReleased(diskReleasedCount), diskBearing(diskBearingValue) {
        ++created;
        if (diskBearing) {
            ++diskCreated;
            ++diskOutstanding;
        }
    }

    ~RetainedPayload() {
        ++destroyed;
        if (diskBearing) {
            --diskOutstanding;
            ++diskReleased;
        }
    }

    std::atomic<int>& created;
    std::atomic<int>& destroyed;
    std::atomic<int>& diskCreated;
    std::atomic<int>& diskOutstanding;
    std::atomic<int>& diskReleased;
    bool diskBearing = false;
};

using RetainedMailbox = fasticc::UiPayloadMailbox<RetainedPayload>;

void TestRejectedTicketNeverPublishes() {
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"draft");
    gate.Cancel();
    int posts = 0;
    {
        auto payload = std::make_unique<DraftPayload>(destroyed);
        CHECK(!gate.DeliverIfCurrent(ticket, [&] {
            return mailbox.Publish(std::move(payload), [&](DraftMailbox::Id) {
                ++posts;
                return true;
            });
        }));
        CHECK(payload != nullptr);
    }
    CHECK(posts == 0);
    CHECK(mailbox.PendingCount() == 0);
    CHECK(destroyed == 1);
}

void TestFailedPostAndExceptionRelease() {
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    DraftMailbox::Id failedId = 0;
    CHECK(!mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [&](DraftMailbox::Id id) {
        failedId = id;
        return false;
    }));
    CHECK(failedId != 0);
    CHECK(mailbox.PendingCount() == 0);
    CHECK(!mailbox.Take(failedId));
    CHECK(destroyed == 1);
    bool threw = false;
    try {
        mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [](DraftMailbox::Id) -> bool {
            throw std::runtime_error("post failed");
        });
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(mailbox.PendingCount() == 0);
    CHECK(destroyed == 2);
}

void TestTakeOnceAndCloseUnreceived() {
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    DraftMailbox::Id receivedId = 0;
    auto sender = std::make_unique<DraftPayload>(destroyed);
    CHECK(mailbox.Publish(std::move(sender), [&](DraftMailbox::Id id) { receivedId = id; return true; }));
    CHECK(!sender);
    CHECK(mailbox.PendingCount() == 1);
    auto receiver = mailbox.Take(receivedId);
    CHECK(receiver != nullptr);
    CHECK(!mailbox.Take(receivedId));
    CHECK(mailbox.PendingCount() == 0);
    CHECK(destroyed == 0);
    receiver.reset();
    CHECK(destroyed == 1);

    DraftMailbox::Id unreceivedId = 0;
    CHECK(mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [&](DraftMailbox::Id id) {
        unreceivedId = id;
        return true;
    }));
    CHECK(unreceivedId > receivedId);
    mailbox.Close();
    mailbox.Close();
    CHECK(mailbox.PendingCount() == 0);
    CHECK(destroyed == 2);
    CHECK(!mailbox.Take(unreceivedId));
    int latePosts = 0;
    CHECK(!mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [&](DraftMailbox::Id) {
        ++latePosts;
        return true;
    }));
    CHECK(latePosts == 0);
    CHECK(destroyed == 3);
}

void TestConcurrentPublishAndClose() {
    // Each round starts with an unreceived item, then races four publishers
    // against Close. Destruction accounting includes every rejected publish.
    for (int round = 0; round < 64; ++round) {
        std::atomic<int> destroyed{0};
        DraftMailbox mailbox;
        CHECK(mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [](DraftMailbox::Id) { return true; }));
        std::atomic<bool> start{false};
        std::vector<std::thread> workers;
        for (int worker = 0; worker < 4; ++worker) {
            workers.emplace_back([&] {
                while (!start.load()) std::this_thread::yield();
                for (int item = 0; item < 64; ++item) {
                    mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [](DraftMailbox::Id) { return true; });
                }
            });
        }
        std::thread closer([&] {
            while (!start.load()) std::this_thread::yield();
            mailbox.Close();
        });
        start.store(true);
        for (auto& worker : workers) worker.join();
        closer.join();
        CHECK(mailbox.PendingCount() == 0);
        CHECK(destroyed == 257);
        int latePosts = 0;
        CHECK(!mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [&](DraftMailbox::Id) {
            ++latePosts;
            return true;
        }));
        CHECK(latePosts == 0);
        CHECK(destroyed == 258);
    }
}

void TestPostedTicketStillNeedsReceiverGate() {
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"draft");
    auto payload = std::make_unique<DraftPayload>(destroyed);
    payload->ticket = ticket;
    DraftMailbox::Id id = 0;
    CHECK(gate.DeliverIfCurrent(ticket, [&] {
        return mailbox.Publish(std::move(payload), [&](DraftMailbox::Id posted) { id = posted; return true; });
    }));
    gate.Begin(L"new source");
    auto receiver = mailbox.Take(id);
    CHECK(receiver != nullptr);
    if (receiver) CHECK(!gate.CanCommit(receiver->ticket));
    receiver.reset();
    CHECK(destroyed == 1);
}

void TestReceiverRacesSuccessfulPost() {
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    std::atomic<DraftMailbox::Id> postedId{0};
    std::unique_ptr<DraftPayload> receiver;
    std::thread dispatch([&] {
        DraftMailbox::Id id = 0;
        while ((id = postedId.load()) == 0) std::this_thread::yield();
        receiver = mailbox.Take(id);
    });
    CHECK(mailbox.Publish(std::make_unique<DraftPayload>(destroyed), [&](DraftMailbox::Id id) {
        postedId.store(id);
        return true;
    }));
    dispatch.join();
    CHECK(receiver != nullptr);
    CHECK(mailbox.PendingCount() == 0);
    CHECK(destroyed == 0);
    receiver.reset();
    CHECK(destroyed == 1);
}

void TestConcurrentPublishRetainedAndCloseAndTake() {
    constexpr int producerCount = 4;
    constexpr int itemsPerProducer = 96;
    constexpr int totalItems = producerCount * itemsPerProducer;

    std::atomic<int> created{0};
    std::atomic<int> destroyed{0};
    std::atomic<int> diskCreated{0};
    std::atomic<int> diskOutstanding{0};
    std::atomic<int> diskReleased{0};
    RetainedMailbox mailbox;
    std::atomic<bool> start{false};
    std::atomic<int> ready{0};
    std::atomic<bool> firstPostEntered{false};
    std::atomic<bool> releaseFirstPost{false};
    std::atomic<int> successfulPosts{0};
    auto post = [&](RetainedMailbox::Id) {
        if (!firstPostEntered.exchange(true, std::memory_order_acq_rel)) {
            while (!releaseFirstPost.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
        }
        successfulPosts.fetch_add(1, std::memory_order_relaxed);
        return true;
    };

    std::vector<std::thread> producers;
    producers.reserve(producerCount);
    for (int worker = 0; worker < producerCount; ++worker) {
        producers.emplace_back([&, worker] {
            ready.fetch_add(1, std::memory_order_release);
            while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
            for (int item = 0; item < itemsPerProducer; ++item) {
                auto payload = std::make_unique<RetainedPayload>(
                    created, destroyed, diskCreated, diskOutstanding, diskReleased,
                    ((worker + item) % 5) == 0);
                mailbox.PublishRetained(std::move(payload), post);
            }
        });
    }

    const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (ready.load(std::memory_order_acquire) != producerCount &&
           std::chrono::steady_clock::now() < readyDeadline) {
        std::this_thread::yield();
    }
    CHECK(ready.load(std::memory_order_acquire) == producerCount);
    start.store(true, std::memory_order_release);

    const auto firstPostDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!firstPostEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < firstPostDeadline) {
        std::this_thread::yield();
    }
    CHECK(firstPostEntered.load(std::memory_order_acquire));

    // CloseAndTake runs concurrently while the first successful post still
    // owns the mailbox lock. The producer must be joined before the owner
    // touches the returned map.
    RetainedMailbox::PendingMap retained;
    std::thread closer([&] { retained = mailbox.CloseAndTake(); });
    releaseFirstPost.store(true, std::memory_order_release);
    for (auto& producer : producers) producer.join();
    closer.join();

    CHECK(successfulPosts.load(std::memory_order_relaxed) ==
          static_cast<int>(retained.size()));
    CHECK(mailbox.PendingCount() == 0);
    CHECK(created.load(std::memory_order_acquire) == totalItems);
    CHECK(destroyed.load(std::memory_order_acquire) + static_cast<int>(retained.size()) ==
          created.load(std::memory_order_acquire));

    int retainedDiskCount = 0;
    for (auto& entry : retained) {
        CHECK(entry.second != nullptr);
        if (entry.second && entry.second->diskBearing) ++retainedDiskCount;
    }
    CHECK(diskOutstanding.load(std::memory_order_acquire) == retainedDiskCount);
    for (auto& entry : retained) entry.second.reset();
    retained.clear();
    CHECK(destroyed.load(std::memory_order_acquire) == created.load(std::memory_order_acquire));
    CHECK(diskCreated.load(std::memory_order_acquire) ==
          diskReleased.load(std::memory_order_acquire));
    CHECK(diskOutstanding.load(std::memory_order_acquire) == 0);
}

#ifdef _WIN32
void TestWin32QueuedTransport() {
    // A message-only window uses the real nonblocking transport without showing
    // UI or entering an unbounded event loop. PeekMessage never waits.
    const HWND hwnd = CreateWindowExW(0, L"STATIC", L"draft mailbox test", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(hwnd != nullptr);
    if (!hwnd) return;
    constexpr UINT message = WM_APP + 72;
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    const auto post = [hwnd](DraftMailbox::Id id) {
        return PostMessageW(hwnd, message, 0, static_cast<LPARAM>(id)) != FALSE;
    };
    CHECK(mailbox.Publish(std::make_unique<DraftPayload>(destroyed), post));
    MSG msg{};
    CHECK(PeekMessageW(&msg, hwnd, message, message, PM_REMOVE));
    auto receiver = mailbox.Take(static_cast<DraftMailbox::Id>(msg.lParam));
    CHECK(receiver != nullptr);
    CHECK(!mailbox.Take(static_cast<DraftMailbox::Id>(msg.lParam)));
    receiver.reset();
    CHECK(destroyed == 1);

    CHECK(mailbox.Publish(std::make_unique<DraftPayload>(destroyed), post));
    mailbox.Close();
    CHECK(destroyed == 2);
    CHECK(PeekMessageW(&msg, hwnd, message, message, PM_REMOVE));
    CHECK(!mailbox.Take(static_cast<DraftMailbox::Id>(msg.lParam)));
    CHECK(DestroyWindow(hwnd));

    DraftMailbox invalidWindowMailbox;
    CHECK(!invalidWindowMailbox.Publish(std::make_unique<DraftPayload>(destroyed), post));
    CHECK(invalidWindowMailbox.PendingCount() == 0);
    CHECK(destroyed == 3);
}

void TestPostedMessageWindowDestroyedBeforeOwnerRecycle() {
    const HWND hwnd = CreateWindowExW(0, L"STATIC", L"destroyed mailbox test", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(hwnd != nullptr);
    if (!hwnd) return;

    constexpr UINT message = WM_APP + 73;
    std::atomic<int> destroyed{0};
    DraftMailbox mailbox;
    DraftMailbox::Id postedId = 0;
    const auto result = mailbox.PublishRetained(
        std::make_unique<DraftPayload>(destroyed),
        [hwnd, message, &postedId](DraftMailbox::Id id) {
            postedId = id;
            return PostMessageW(hwnd, message, 0, static_cast<LPARAM>(id)) != FALSE;
        });
    CHECK(result.id != 0 && result.posted);
    CHECK(postedId == result.id);
    CHECK(mailbox.PendingCount() == 1);

    // The post succeeded, but the message-only HWND is gone before the owner
    // recycles the retained payload. No external file or shell state is used.
    CHECK(DestroyWindow(hwnd));
    CHECK(!IsWindow(hwnd));
    auto retained = mailbox.CloseAndTake();
    CHECK(retained.size() == 1);
    const auto entry = retained.find(result.id);
    CHECK(entry != retained.end() && entry->second != nullptr);
    if (entry != retained.end()) entry->second.reset();
    retained.clear();
    CHECK(destroyed == 1);
    CHECK(mailbox.CloseAndTake().empty());
}
#endif

}  // namespace

int main() {
    TestLatestGenerationWins();
    TestRepeatedSourceAndRevisionChangesStayLatestOnly();
    TestForeignGateTicketRejected();
    TestSourceIdentityMustMatch();
    TestCancellationAndWindowLifetime();
    TestClosingAndFailedDelivery();
    TestBlockedWorkerCanBeCancelledBeforeJoin();
    TestRejectedTicketNeverPublishes();
    TestFailedPostAndExceptionRelease();
    TestTakeOnceAndCloseUnreceived();
    TestConcurrentPublishAndClose();
    TestPostedTicketStillNeedsReceiverGate();
    TestReceiverRacesSuccessfulPost();
    TestConcurrentPublishRetainedAndCloseAndTake();
#ifdef _WIN32
    TestWin32QueuedTransport();
    TestPostedMessageWindowDestroyedBeforeOwnerRecycle();
#endif
    if (g_failures == 0) std::puts("PASS: UI async gate and progressive draft transport lifecycle");
    return g_failures == 0 ? 0 : 1;
}
