/**
 * @file os/rtos_sim.hpp
 * @brief Deterministic simulation RTOS for desktop builds: every task is a
 * fiber, and all fibers run one at a time in virtual time
 *
 * Selected instead of the threaded mock (os/rtos_mock.hpp) when
 * LORAMESHER_RTOS_SIM is defined. The class keeps the name and the public
 * interface of the threaded mock, so test code builds unchanged.
 */
#pragma once

#include "config/system_config.hpp"

#if defined(LORAMESHER_BUILD_NATIVE) && defined(LORAMESHER_RTOS_SIM)

#if !defined(__unix__) && !defined(__APPLE__)
#error "LORAMESHER_RTOS_SIM needs POSIX (mmap, ucontext): build on Linux or WSL"
#endif

#include <cxxabi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include "os/fiber_context.hpp"
#include "os/rtos.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace os {

/**
 * @class TaskTerminationException
 * @brief Exception thrown when a task needs to be terminated during RTOS operations
 */
class TaskTerminationException : public std::exception {
   public:
    const char* what() const noexcept override {
        return "Task terminated by RTOS";
    }
};

/**
 * @class RTOSMock
 * @brief Cooperative, single-threaded, virtual-time RTOS for simulation
 *
 * Every task is a fiber with its own stack. Exactly one fiber runs at a time,
 * on the thread that drives the scheduler, and it runs until it blocks in an
 * RTOS call; no real-time waits are involved. The scheduler keeps a FIFO
 * ready queue and a min-heap of timed waits ordered by (deadline, task order
 * key, registration order). advanceTime() takes events one at a time
 * (task wake-ups, then timers, then external events at equal instants) and
 * runs every ready fiber until none is ready before it takes the next one,
 * so a run depends only on the seed.
 *
 * Calls from threads other than the scheduling one are serialized by a lock.
 * A blocking call from the thread that drives the clock runs the scheduler
 * itself until the wait ends; a blocking call from any other thread waits
 * until advanceTime() satisfies it or reaches its deadline
 * (see HasExternalWait()).
 *
 * Real-time mode is limited: fibers only run while the driving thread is in
 * a blocking RTOS call.
 */
class RTOSMock : public RTOS {
   private:
    struct TaskInfo;

    /// Links of a task in one TaskList
    struct ListLinks {
        TaskInfo* prev = nullptr;
        TaskInfo* next = nullptr;
    };

    /// Intrusive FIFO list of tasks
    struct TaskList {
        TaskInfo* head = nullptr;
        TaskInfo* tail = nullptr;
    };

    /// Tasks blocked on one queue side, in the order they blocked
    using WaitList = TaskList;

   public:
    /// Virtual time value (ms) set whenever the mock switches to virtual time
    static constexpr uint64_t kVirtualEpochMs = 1'000'000;

    /// Seed of the GetRandom() generators until SeedRandom() is called
    static constexpr uint32_t kDefaultRandomSeed = 42;

    /// Kept for interface compatibility; the simulation never waits in real
    /// time for tasks to block
    static constexpr uint32_t kReblockTimeoutMs = 1000;

    /// Upper bound of events processed at one virtual instant; exceeding it
    /// means some task re-arms a zero-length wait forever
    static constexpr uint32_t kMaxEventsPerInstant = 100000;

    /// Upper bound of fiber resumptions in one run of the ready queue;
    /// exceeding it means some task yields forever without blocking
    static constexpr uint32_t kMaxResumesPerRun = 1000000;

    /**
     * @brief Struct representing a timer callback registration
     */
    struct TimerCallback {
        std::function<void()>
            callback;         ///< Function to call when timer expires
        uint64_t expiryTime;  ///< Virtual time when the timer expires
        uint32_t period;      ///< Period for repeating timers (0 for one-shot)
        bool active;          ///< Whether the timer is active
    };

    /**
     * @brief Source of virtual-time events outside the RTOS (e.g. a simulated
     * radio network) that advanceTime() interleaves with task wake-ups
     */
    class VirtualEventSource {
       public:
        virtual ~VirtualEventSource() = default;

        /**
         * @brief Virtual time of the earliest pending event, if any
         */
        virtual std::optional<uint64_t> NextEventTime() = 0;

        /**
         * @brief Process the earliest pending event; called with the virtual
         * clock set to that event's time
         *
         * @param now Current virtual time in milliseconds
         */
        virtual void ProcessNextEvent(uint64_t now) = 0;
    };

    /**
     * @brief Enum defining time modes available in the RTOS mock
     */
    enum class TimeMode {
        kRealTime,    ///< Use system real-time clock
        kVirtualTime  ///< Use virtual time that can be manually advanced
    };

    /**
     * @brief Kind of a blocking wait
     */
    enum class WaitKind : uint8_t { kDelay, kNotify, kQueue, kPark, kOther };

    /**
     * @brief Queue storage: a ring of fixed-size items and the blocked tasks
     */
    struct QueueData {
        uint32_t maxSize;              ///< Capacity in items
        uint32_t itemSize;             ///< Item size in bytes
        std::vector<uint8_t> storage;  ///< maxSize * itemSize bytes
        uint32_t head = 0;             ///< Index of the oldest item
        uint32_t count = 0;            ///< Items stored
        WaitList receivers;            ///< Tasks waiting for an item
        WaitList senders;              ///< Tasks waiting for room
    };

    /**
     * @brief A node's request to deep-sleep, recorded by DeepSleep()
     */
    struct DeepSleepRequest {
        std::string node_address;  ///< Node that asked to sleep
        uint64_t wake_at_ms;       ///< Virtual time at which it wakes up
    };

    RTOSMock() : driver_thread_(std::this_thread::get_id()) {}

    /**
     * @brief Fibers still alive at exit are abandoned, not unwound
     */
    ~RTOSMock() override = default;

    RTOSMock(const RTOSMock&) = delete;
    RTOSMock& operator=(const RTOSMock&) = delete;

    /**
     * @brief Sets the time mode
     *
     * Switching to virtual time resets every node clock and sets the clock
     * to kVirtualEpochMs. The calling thread becomes the one that drives the
     * clock.
     *
     * @param mode The time mode to use (real or virtual)
     */
    void setTimeMode(TimeMode mode) {
        ApiLock lock(*this);
        driver_thread_.store(std::this_thread::get_id());
        if (mode == TimeMode::kRealTime &&
            time_mode_ == TimeMode::kVirtualTime) {
            virtual_time_ms_.store(SteadyMs(), std::memory_order_release);
        } else if (mode == TimeMode::kVirtualTime &&
                   time_mode_ == TimeMode::kRealTime) {
            ResetNodeClocks();
            virtual_time_ms_.store(kVirtualEpochMs, std::memory_order_release);
        }
        time_mode_.store(mode, std::memory_order_release);
    }

    /**
     * @brief Gets the current time mode
     */
    TimeMode getTimeMode() const {
        return time_mode_.load(std::memory_order_acquire);
    }

    /**
     * @brief Advances the virtual time by the specified number of milliseconds
     *
     * Only has an effect in virtual time mode. First runs every fiber made
     * ready since the last call. Then time advances event by event: the
     * clock jumps to the earliest pending deadline (task wait, timer, or
     * @p source event), that single event is processed, and every fiber it
     * makes ready runs until none is ready before the next event is taken.
     * Events at the same instant are processed task wake-ups first (ordered
     * by task key), then waits of other threads, then timers, then @p source
     * events. An instant with more than kMaxEventsPerInstant events is
     * counted as a reblock timeout and ends the call at that instant.
     *
     * @param ms Number of milliseconds to advance
     * @param source Optional external event source interleaved with task
     *        wake-ups
     * @return The new virtual time value in milliseconds
     */
    uint64_t advanceTime(uint32_t ms, VirtualEventSource* source = nullptr) {
        ApiLock lock(*this);
        if (getTimeMode() != TimeMode::kVirtualTime) {
            LOG_WARNING("MOCK: Cannot advance time in real-time mode");
            return getTickCount();
        }
        driver_thread_.store(std::this_thread::get_id());

        RunUntilIdle();

        const uint64_t target = NowMs() + ms;
        uint64_t instant = 0;
        uint32_t events_at_instant = 0;

        while (true) {
            std::optional<Event> event = FindNextEvent(source);
            if (!event || event->time > target) {
                break;
            }
            SetVirtualTime(std::max(event->time, NowMs()));
            ProcessEvent(*event, source);
            RunUntilIdle();

            if (event->time != instant) {
                instant = event->time;
                events_at_instant = 0;
            }
            if (++events_at_instant > kMaxEventsPerInstant) {
                reblock_timeouts_.fetch_add(1, std::memory_order_relaxed);
                LOG_ERROR(
                    "MOCK: more than %u events at virtual time %llu ms; "
                    "stopping there",
                    kMaxEventsPerInstant, (unsigned long long)instant);
                return instant;
            }
        }

        if (target > NowMs()) {
            SetVirtualTime(target);
        }
        return target;
    }

    /**
     * @brief Gets the current virtual time value in milliseconds
     */
    uint64_t getVirtualTime() const {
        return virtual_time_ms_.load(std::memory_order_acquire);
    }

    /**
     * @brief Creates a task as a fiber that first runs when it is scheduled
     *
     * Tasks are ordered by the node address of the creator, the task name
     * and a per-(address, name) counter.
     *
     * @param taskFunction Function to be executed by the task
     * @param name Name of the task
     * @param stackSize Stack budget checked by the stack usage sampling
     * @param parameters Parameters to pass to the task function
     * @param priority Task priority (unused)
     * @param taskHandle Pointer to store the task handle
     * @return true if task creation was successful
     */
    bool CreateTask(TaskFunction_t taskFunction, const char* name,
                    uint32_t stackSize, void* parameters, uint32_t priority,
                    TaskHandle_t* taskHandle) override {
        ApiLock lock(*this);
        auto task = std::make_unique<TaskInfo>();
        task->owner = this;
        task->id = ++next_task_id_;
        task->name = name ? name : "unnamed";
        task->stack_size = stackSize;
        task->priority = priority;
        task->function = std::move(taskFunction);
        task->parameters = parameters;

        std::string order_base =
            std::string(CurrentNodeAddress()) + "/" + task->name;
        uint32_t index = task_name_counts_[order_base]++;
        char suffix[16];
        snprintf(suffix, sizeof(suffix), "#%010u", index);
        task->order_key = order_base + suffix;

        if (!AllocateFiber(*task)) {
            LOG_ERROR("MOCK: Could not allocate a stack for task '%s'",
                      task->name.c_str());
            return false;
        }

        TaskInfo* raw = task.get();
        live_tasks_.insert(raw);
        tasks_.emplace(raw->id, std::move(task));
        MakeReady(raw);

        if (taskHandle) {
            *taskHandle = raw;
        }
        return true;
    }

    /**
     * @brief Deletes a task
     *
     * The task sees a stop request: its blocked call returns an error or, in
     * a delay, throws TaskTerminationException. A task other than the
     * caller runs at once until its function returns; the caller deleting
     * itself goes on until its next RTOS wait.
     *
     * @param taskHandle Handle to the task to be deleted
     */
    void DeleteTask(TaskHandle_t taskHandle) override {
        ApiLock lock(*this);
        TaskInfo* task = FindTask(taskHandle);
        if (!task) {
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
            LOG_WARNING("MOCK: Task handle %p not found in tasks map",
                        taskHandle);
            return;
        }
        CountTaskHandleUse(*task, /*is_delete=*/true);
        RequestStop(*task);

        if (task->state == FiberState::kRunning) {
            // The caller itself, or a task that is resuming the caller
            task->deleted = true;
            return;
        }

        for (uint32_t i = 0;
             task->state != FiberState::kFinished && i < kMaxDeleteResumes;
             ++i) {
            Detach(*task);
            Resume(*task);
        }
        if (task->state != FiberState::kFinished) {
            LOG_WARNING("MOCK: Task '%s' did not exit cleanly",
                        task->name.c_str());
            Detach(*task);
            task->state = FiberState::kAbandoned;
            live_tasks_.erase(task);
            return;
        }
        Destroy(task);
    }

    /**
     * @brief Stop every task of a node at once, as a power cut does
     *
     * Each task sees a stop request wherever it is: a delay unwinds the task
     * and a wait returns an error. The tasks unwind the next time the
     * scheduler runs; their handles stay valid for DeleteTask(), which does
     * not count them as misuse.
     *
     * @param node_address Node address as passed to
     *        SetCurrentTaskNodeAddress() (e.g. "0x1001")
     */
    void PowerOffNodeTasks(const std::string& node_address) {
        ApiLock lock(*this);
        for (auto& [id, task] : tasks_) {
            if (node_address == task->node_address) {
                task->powered_off = true;
                RequestStop(*task);
                Wake(*task);
            }
        }
    }

    /**
     * @brief Suspends a task
     *
     * A task blocked waiting for a notification or a queue item wakes up and
     * parks at its next ShouldStopOrPause().
     *
     * @param taskHandle Handle to the task, nullptr for the calling task
     * @return true if task was successfully suspended, false otherwise
     */
    bool SuspendTask(TaskHandle_t taskHandle) override {
        ApiLock lock(*this);
        TaskInfo* task = nullptr;
        if (taskHandle) {
            task = FindTask(taskHandle);
            if (!task) {
                invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
                LOG_WARNING("MOCK: Task handle %p not found for suspension",
                            taskHandle);
                return false;
            }
            CountTaskHandleUse(*task, /*is_delete=*/false);
        } else {
            task = CurrentTask();
            if (!task) {
                LOG_WARNING("MOCK: SuspendTask(nullptr) outside a task");
                return false;
            }
        }
        if (task->suspended) {
            return true;
        }
        task->suspended = true;
        if (task->state == FiberState::kBlocked && task->wakes_on_suspend) {
            Wake(*task);
        }
        return true;
    }

    /**
     * @brief Resumes a suspended task
     * @param taskHandle Handle to the task to be resumed
     * @return true if task was successfully resumed, false otherwise
     */
    bool ResumeTask(TaskHandle_t taskHandle) override {
        ApiLock lock(*this);
        TaskInfo* task = nullptr;
        if (taskHandle) {
            task = FindTask(taskHandle);
            if (!task) {
                invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
                LOG_WARNING("MOCK: Task handle %p not found for resume",
                            taskHandle);
                return false;
            }
            CountTaskHandleUse(*task, /*is_delete=*/false);
        } else {
            // vTaskResume(NULL) is an assertion failure on FreeRTOS
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
            task = CurrentTask();
            if (!task) {
                LOG_WARNING("MOCK: ResumeTask(nullptr) outside a task");
                return false;
            }
        }
        if (!task->suspended) {
            return true;
        }
        task->suspended = false;
        if (task->state == FiberState::kBlocked &&
            (task->wait_kind == WaitKind::kPark || task->wakes_on_suspend)) {
            Wake(*task);
        }
        return true;
    }

    /**
     * @brief Checks if the current task should pause or stop
     *
     * Parks a suspended task until it is resumed, stopped, or 500 s of
     * virtual time pass.
     *
     * @return true if the task should stop, false to continue
     */
    bool ShouldStopOrPause() override {
        ApiLock lock(*this);
        TaskInfo* task = CurrentTask();
        if (!task) {
            return true;
        }
        SampleStackUsage(
            *task, reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
        if (task->stop_requested) {
            return true;
        }
        if (task->suspended) {
            const uint64_t deadline = NowMs() + kSuspendParkMs;
            while (task->suspended && !task->stop_requested) {
                if (!Block(*task, WaitKind::kPark, deadline, nullptr)) {
                    break;
                }
            }
            if (task->stop_requested) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Create a queue of @p length items of @p itemSize bytes
     */
    QueueHandle_t CreateQueue(uint32_t length, uint32_t itemSize) override {
        auto* q = new QueueData{};
        q->maxSize = length;
        q->itemSize = itemSize;
        q->storage.resize(static_cast<size_t>(length) * itemSize);
        return q;
    }

    void DeleteQueue(QueueHandle_t queue) override {
        if (!queue) {
            return;
        }
        ApiLock lock(*this);
        auto* q = static_cast<QueueData*>(queue);
        for (WaitList* list : {&q->receivers, &q->senders}) {
            TaskInfo* task = list->head;
            while (task) {
                TaskInfo* next = task->wait_links.next;
                LOG_WARNING("MOCK: Deleting a queue task '%s' waits on",
                            task->name.c_str());
                task->wait_list = nullptr;
                task->wait_links = {};
                task = next;
            }
        }
        delete q;
    }

    QueueResult SendToQueue(QueueHandle_t queue, const void* item,
                            uint32_t timeout) override {
        if (!queue || !item) {
            return QueueResult::kError;
        }
        ApiLock lock(*this);
        auto* q = static_cast<QueueData*>(queue);
        TaskInfo* task = CurrentTask();

        if (q->count >= q->maxSize) {
            if (timeout == 0) {
                return QueueResult::kFull;
            }
            if (task) {
                if (task->stop_requested) {
                    return QueueResult::kError;
                }
                const uint64_t deadline = NowMs() + timeout;
                while (q->count >= q->maxSize && !task->stop_requested) {
                    if (!Block(*task, WaitKind::kQueue, deadline,
                               &q->senders)) {
                        break;
                    }
                }
                if (q->count >= q->maxSize) {
                    return task->stop_requested ? QueueResult::kError
                                                : QueueResult::kTimeout;
                }
            } else if (!WaitAsHost(NowMs() + timeout,
                                   [q]() { return q->count < q->maxSize; })) {
                return QueueResult::kTimeout;
            }
        }

        const size_t tail = (q->head + q->count) % q->maxSize;
        std::memcpy(q->storage.data() + tail * q->itemSize, item, q->itemSize);
        ++q->count;
        WakeAll(q->receivers);
        return QueueResult::kOk;
    }

    QueueResult SendToQueueISR(QueueHandle_t queue, const void* item) override {
        return SendToQueue(queue, item, 0);
    }

    QueueResult ReceiveFromQueue(QueueHandle_t queue, void* buffer,
                                 uint32_t timeout) override {
        if (!queue || !buffer) {
            return QueueResult::kError;
        }
        ApiLock lock(*this);
        auto* q = static_cast<QueueData*>(queue);
        TaskInfo* task = CurrentTask();

        if (q->count == 0) {
            if (timeout == 0) {
                return QueueResult::kEmpty;
            }
            if (task) {
                if (task->stop_requested) {
                    return QueueResult::kError;
                }
                // A suspended task returns at once so that its loop parks
                if (task->suspended) {
                    return QueueResult::kTimeout;
                }
                const uint64_t deadline = NowMs() + timeout;
                bool woken = true;
                while (q->count == 0 && !task->stop_requested &&
                       !task->suspended) {
                    task->wakes_on_suspend = true;
                    woken =
                        Block(*task, WaitKind::kQueue, deadline, &q->receivers);
                    if (!woken) {
                        break;
                    }
                }
                if (task->stop_requested) {
                    return QueueResult::kError;
                }
                if (!woken && q->count == 0) {
                    return QueueResult::kTimeout;
                }
            } else if (!WaitAsHost(NowMs() + timeout,
                                   [q]() { return q->count > 0; })) {
                return QueueResult::kTimeout;
            }
        }

        if (task && task->stop_requested) {
            return QueueResult::kError;
        }
        if (q->count == 0) {
            return QueueResult::kEmpty;
        }

        std::memcpy(buffer, q->storage.data() + q->head * q->itemSize,
                    q->itemSize);
        q->head = (q->head + 1) % q->maxSize;
        --q->count;
        WakeAll(q->senders);
        return QueueResult::kOk;
    }

    uint32_t getQueueMessagesWaiting(QueueHandle_t queue) override {
        if (!queue) {
            return 0;
        }
        ApiLock lock(*this);
        return static_cast<QueueData*>(queue)->count;
    }

    /**
     * @brief Delays the current task for the specified time
     *
     * Throws TaskTerminationException when the task is deleted or powered
     * off before or during the delay. Outside a task, see DelayOutsideTask().
     *
     * @param ms Number of milliseconds to delay
     */
    void delay(uint32_t ms) override {
        if (!CurrentTask()) {
            DelayOutsideTask(ms);
            return;
        }
        ApiLock lock(*this);
        TaskInfo* task = CurrentTask();
        if (task->stop_requested || task->delay_interrupted) {
            throw TaskTerminationException();
        }
        if (ms == 0) {
            return;
        }
        const uint64_t deadline = NowMs() + ms;
        while (!task->stop_requested && !task->delay_interrupted) {
            if (!Block(*task, WaitKind::kDelay, deadline, nullptr)) {
                break;
            }
        }
        if (task->stop_requested || task->delay_interrupted) {
            throw TaskTerminationException();
        }
    }

    /**
     * @brief Sleep @p ms as counted by the node's sleep clock
     *
     * With a sleep-clock error (SetSleepClockError()) less or more virtual
     * time passes. The node's clock stands still during the sleep and then
     * jumps forward by the count. A wake-up set with SetLightSleepWakeAfter()
     * ends the sleep before @p ms.
     *
     * @return Milliseconds the sleep clock counted
     */
    uint32_t LightSleep(uint32_t ms) override {
        const std::string node = GetCurrentTaskNodeAddress();
        const int32_t ppm = SleepClockErrorOfCurrentNode();
        const uint64_t clock_per_million =
            static_cast<uint64_t>(1000000 + static_cast<int64_t>(ppm));
        auto real_ms = static_cast<uint32_t>(static_cast<uint64_t>(ms) *
                                             1000000 / clock_per_million);
        const uint32_t wake_after_ms = LightSleepWakeOfCurrentNode();
        if (wake_after_ms != 0 && wake_after_ms < real_ms) {
            real_ms = wake_after_ms;
            ms = static_cast<uint32_t>(static_cast<uint64_t>(real_ms) *
                                       clock_per_million / 1000000);
        }
        const uint32_t tick_before = getTickCount();
        {
            std::lock_guard<std::mutex> lock(node_clock_mutex_);
            frozen_ticks_ms_[node] = tick_before;
            has_node_tick_offsets_.store(true, std::memory_order_release);
        }
        delay(real_ms);
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        frozen_ticks_ms_.erase(node);
        node_tick_offsets_ms_[node] = tick_before + ms - BaseTickCount();
        return ms;
    }

    /**
     * @brief Set the error of a node's sleep clock
     *
     * @param node_address Node address (e.g. "0x1001")
     * @param ppm Error in parts per million (positive: the clock runs fast)
     */
    void SetSleepClockError(const std::string& node_address, int32_t ppm) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        sleep_clock_errors_ppm_[node_address] = ppm;
    }

    /**
     * @brief Wake a node from every light sleep after a given time
     *
     * @param node_address Node address (e.g. "0x1001")
     * @param real_ms Longest time a light sleep lasts, 0 for no limit
     */
    void SetLightSleepWakeAfter(const std::string& node_address,
                                uint32_t real_ms) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        light_sleep_wake_after_ms_[node_address] = real_ms;
    }

    /**
     * @brief Record a deep-sleep request and park the calling task
     *
     * The task never returns, like a real deep sleep: it stays parked until
     * the test powers the node off (deleting the task ends the park).
     */
    void DeepSleep(uint32_t ms) override {
        {
            std::lock_guard<std::mutex> lock(node_clock_mutex_);
            deep_sleep_requests_.push_back(
                {GetCurrentTaskNodeAddress(), getVirtualTime() + ms});
        }
        while (true) {
            delay(kDeepSleepParkMs);
        }
    }

    /**
     * @brief Hand over the deep-sleep requests recorded since the last call
     */
    std::vector<DeepSleepRequest> TakeDeepSleepRequests() {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        return std::exchange(deep_sleep_requests_, {});
    }

    /**
     * @brief Persistent clock: virtual time plus the node's clock offset
     */
    uint64_t GetPersistentTimeUs() override {
        const uint64_t time_us =
            static_cast<uint64_t>(BaseTickCount()) * 1000ULL;
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        auto it =
            persistent_clock_offsets_us_.find(GetCurrentTaskNodeAddress());
        return it == persistent_clock_offsets_us_.end()
                   ? time_us
                   : time_us + static_cast<uint64_t>(it->second);
    }

    /**
     * @brief Shift a node's persistent clock, emulating RTC clock error
     *
     * @param node_address Node address (e.g. "0x1001")
     * @param offset_us Offset added to the node's persistent clock
     */
    void SetPersistentClockOffset(const std::string& node_address,
                                  int64_t offset_us) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        persistent_clock_offsets_us_[node_address] = offset_us;
    }

    void ContinueTickCountFrom(uint32_t tick_ms) override {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        node_tick_offsets_ms_[GetCurrentTaskNodeAddress()] =
            tick_ms - BaseTickCount();
        has_node_tick_offsets_.store(true, std::memory_order_release);
    }

    /**
     * @brief Forget every node's clock offsets and deep-sleep requests
     */
    void ResetNodeClocks() {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        deep_sleep_requests_.clear();
        persistent_clock_offsets_us_.clear();
        node_tick_offsets_ms_.clear();
        frozen_ticks_ms_.clear();
        sleep_clock_errors_ppm_.clear();
        light_sleep_wake_after_ms_.clear();
        has_node_tick_offsets_.store(false, std::memory_order_release);
    }

    /**
     * @brief Forget a node's tick offset, as when it powers off
     */
    void ResetNodeTickCount(const std::string& node_address) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        node_tick_offsets_ms_.erase(node_address);
        frozen_ticks_ms_.erase(node_address);
    }

    /**
     * @brief Current time in milliseconds of the calling node
     *
     * The shared clock plus the calling node's offset after
     * ContinueTickCountFrom(); it stands still while the node light-sleeps.
     */
    uint32_t getTickCount() override {
        const uint32_t base = BaseTickCount();
        if (!has_node_tick_offsets_.load(std::memory_order_acquire)) {
            return base;
        }
        const std::string node = GetCurrentTaskNodeAddress();
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        if (auto frozen = frozen_ticks_ms_.find(node);
            frozen != frozen_ticks_ms_.end()) {
            return frozen->second;
        }
        auto it = node_tick_offsets_ms_.find(node);
        return it == node_tick_offsets_ms_.end() ? base : base + it->second;
    }

    /**
     * @brief Time shared by every node: real or virtual time in milliseconds
     */
    uint32_t BaseTickCount() { return static_cast<uint32_t>(NowMs()); }

    void StartScheduler() override {}

    /**
     * @brief Free stack bytes of a task, from its peak sampled usage
     * @param taskHandle Handle to the task, or nullptr for the current task
     */
    uint32_t getTaskStackWatermark(TaskHandle_t taskHandle) override {
        ApiLock lock(*this);
        TaskInfo* task = taskHandle ? FindTask(taskHandle) : CurrentTask();
        return task ? ComputeFreeStackBytes(*task) : 0;
    }

    /**
     * @brief Gets the current state of a task
     * @param taskHandle Handle to the task, or nullptr for the current task
     */
    TaskState getTaskState(TaskHandle_t taskHandle) override {
        ApiLock lock(*this);
        TaskInfo* task = taskHandle ? FindTask(taskHandle) : CurrentTask();
        if (!task) {
            return TaskState::kUnknown;
        }
        return task->suspended ? TaskState::kSuspended : TaskState::kRunning;
    }

    std::vector<TaskStats> getSystemTaskStats() override {
        ApiLock lock(*this);
        std::vector<TaskStats> stats;
        for (const auto& [id, task] : tasks_) {
            stats.push_back(
                TaskStats{.name = task->name,
                          .state = task->suspended ? TaskState::kSuspended
                                                   : TaskState::kRunning,
                          .stackWatermark = ComputeFreeStackBytes(*task),
                          .runtime = 0});
        }
        return stats;
    }

    void* RegisterISR(void (*callback)(), uint8_t pin = 0,
                      int mode = 0) override {
        (void)pin;
        (void)mode;
        std::lock_guard<std::mutex> lock(isr_mutex_);
        registered_isrs_.push_back(callback);
        return reinterpret_cast<void*>(callback);
    }

    /**
     * @brief Call a registered ISR (test helper)
     */
    void triggerISR(void* handle) {
        auto callback = reinterpret_cast<void (*)()>(handle);
        if (callback) {
            callback();
        }
    }

    void NotifyTaskFromISR(TaskHandle_t task_handle) override {
        ApiLock lock(*this);
        TaskInfo* task = task_handle ? FindTask(task_handle) : CurrentTask();
        if (task) {
            SetNotificationPending(*task);
        }
    }

    QueueResult NotifyTask(TaskHandle_t task_handle, uint32_t value) override {
        (void)value;
        ApiLock lock(*this);
        TaskInfo* task = task_handle ? FindTask(task_handle) : CurrentTask();
        if (!task) {
            return QueueResult::kError;
        }
        SetNotificationPending(*task);
        return QueueResult::kOk;
    }

    /**
     * @brief Wait for a notification of the calling task
     *
     * MAX_DELAY waits one hour of virtual time. A suspension or resume that
     * happens during the wait ends it with kTimeout while suspended.
     */
    QueueResult WaitForNotify(uint32_t timeout) override {
        ApiLock lock(*this);
        TaskInfo* task = CurrentTask();
        if (!task || task->stop_requested) {
            return QueueResult::kError;
        }
        if (!task->suspended && task->notification_pending) {
            task->notification_pending = false;
            return QueueResult::kOk;
        }
        if (timeout == 0) {
            return QueueResult::kTimeout;
        }

        const bool initial_suspended = task->suspended;
        const uint64_t deadline =
            NowMs() + (timeout == MAX_DELAY ? kNotifyForeverMs : timeout);
        auto satisfied = [task, initial_suspended]() {
            return task->stop_requested ||
                   (!task->suspended && task->notification_pending) ||
                   task->suspended != initial_suspended;
        };
        while (!satisfied()) {
            task->wakes_on_suspend = true;
            if (!Block(*task, WaitKind::kNotify, deadline, nullptr)) {
                break;
            }
        }

        if (task->stop_requested) {
            return QueueResult::kError;
        }
        if (task->suspended) {
            return QueueResult::kTimeout;
        }
        if (task->notification_pending) {
            task->notification_pending = false;
            return QueueResult::kOk;
        }
        return QueueResult::kTimeout;
    }

    /**
     * @brief Creates a binary semaphore: a queue of length 1, initially empty
     */
    SemaphoreHandle_t CreateBinarySemaphore() override {
        return CreateQueue(1, sizeof(uint8_t));
    }

    /**
     * @brief Creates a counting semaphore: a queue of @p maxCount tokens
     */
    SemaphoreHandle_t CreateCountingSemaphore(uint32_t maxCount,
                                              uint32_t initialCount) override {
        initialCount = std::min(initialCount, maxCount);
        QueueHandle_t queue = CreateQueue(maxCount, sizeof(uint8_t));
        const uint8_t token = 1;
        for (uint32_t i = 0; i < initialCount; i++) {
            SendToQueue(queue, &token, 0);
        }
        return queue;
    }

    void DeleteSemaphore(SemaphoreHandle_t semaphore) override {
        DeleteQueue(semaphore);
    }

    bool TakeSemaphore(SemaphoreHandle_t semaphore, uint32_t timeout) override {
        uint8_t token;
        return ReceiveFromQueue(semaphore, &token, timeout) == QueueResult::kOk;
    }

    bool GiveSemaphore(SemaphoreHandle_t semaphore) override {
        const uint8_t token = 1;
        return SendToQueue(semaphore, &token, 0) == QueueResult::kOk;
    }

    bool GiveSemaphoreFromISR(SemaphoreHandle_t semaphore) override {
        return GiveSemaphore(semaphore);
    }

    /**
     * @brief Creates a system semaphore: a real mutex, independent of the
     * scheduler and of virtual time
     *
     * The mutex has process lifetime: it is never destroyed while it might
     * still be locked during static shutdown.
     */
    SemaphoreHandle_t CreateSystemSemaphore() override {
        return static_cast<SemaphoreHandle_t>(new std::timed_mutex());
    }

    bool TakeSystemSemaphore(SemaphoreHandle_t semaphore,
                             uint32_t timeout) override {
        if (!semaphore) {
            return false;
        }
        auto* mutex = static_cast<std::timed_mutex*>(semaphore);
        if (timeout == 0) {
            return mutex->try_lock();
        }
        if (timeout == MAX_DELAY) {
            mutex->lock();
            return true;
        }
        return mutex->try_lock_for(std::chrono::milliseconds(timeout));
    }

    bool GiveSystemSemaphore(SemaphoreHandle_t semaphore) override {
        if (!semaphore) {
            return false;
        }
        static_cast<std::timed_mutex*>(semaphore)->unlock();
        return true;
    }

    void DeleteSystemSemaphore(SemaphoreHandle_t semaphore) override {
        if (!semaphore) {
            return;
        }
        auto* mutex = static_cast<std::timed_mutex*>(semaphore);
        if (mutex->try_lock()) {
            mutex->unlock();
            delete mutex;
        }
    }

    /**
     * @brief Put the calling task at the back of the ready queue
     *
     * Outside a task, the thread that drives the clock runs the ready tasks
     * until none is ready; other threads return at once.
     */
    void YieldTask() override {
        ApiLock lock(*this);
        TaskInfo* task = CurrentTask();
        if (!task) {
            if (IsDriverThread()) {
                RunUntilIdle();
            }
            return;
        }
        MakeReady(task);
        SwitchOut(*task);
    }

    /**
     * @brief Registers a timer callback run by advanceTime()
     *
     * @param callback Function to call when timer expires
     * @param delayMs Delay before first trigger in milliseconds
     * @param periodMs Repeat period (0 for one-shot timer)
     * @return Timer ID for later management
     */
    uint32_t createTimer(std::function<void()> callback, uint32_t delayMs,
                         uint32_t periodMs = 0) {
        ApiLock lock(*this);
        TimerCallback timer;
        timer.callback = std::move(callback);
        timer.expiryTime = NowMs() + delayMs;
        timer.period = periodMs;
        timer.active = true;
        timer_callbacks_.push_back(std::move(timer));
        const size_t index = timer_callbacks_.size() - 1;
        PushTimerExpiry(index);
        return static_cast<uint32_t>(index);
    }

    /**
     * @brief Stops a previously created timer
     *
     * @param timerId ID of the timer to stop
     * @return true if timer was found and stopped, false otherwise
     */
    bool stopTimer(uint32_t timerId) {
        ApiLock lock(*this);
        if (timerId >= timer_callbacks_.size()) {
            LOG_WARNING("MOCK: Invalid timer ID %u", timerId);
            return false;
        }
        timer_callbacks_[timerId].active = false;
        return true;
    }

    /**
     * @brief Draw a random value from the caller's random stream
     *
     * Every node owns an independent stream, selected by the node address of
     * the caller and seeded from the SeedRandom() seed and that address.
     * Non-task threads share one separate stream; a task without a node
     * address uses a stream keyed by its task name.
     *
     * @return Uniformly distributed 32-bit value
     */
    uint32_t GetRandom() override {
        std::string key = RandomStreamKey();
        std::lock_guard<std::mutex> lock(prng_mutex_);
        auto it = prng_streams_.find(key);
        if (it == prng_streams_.end()) {
            std::seed_seq seq{prng_seed_, HashStreamKey(key)};
            it = prng_streams_.emplace(key, std::mt19937(seq)).first;
        }
        return prng_distribution_(it->second);
    }

    /**
     * @brief Seed every random stream for deterministic sequences in tests
     *
     * @param seed The seed value
     */
    void SeedRandom(uint32_t seed) {
        std::lock_guard<std::mutex> lock(prng_mutex_);
        prng_seed_ = seed;
        prng_streams_.clear();
    }

    /**
     * @brief Set the node address of the calling task, or of the calling
     * thread outside a task
     * @param address The node address (e.g., "0x1001"), max 7 chars
     */
    void SetCurrentTaskNodeAddress(const char* address) override {
        snprintf(CurrentNodeAddressBuffer(), kNodeAddressSize, "%s",
                 address ? address : "");
    }

    /**
     * @brief Node address of the calling task, or of the calling thread
     * outside a task
     * @return The node address, or "" if not set
     */
    const char* GetCurrentTaskNodeAddress() const override {
        return CurrentNodeAddress();
    }

    /**
     * @brief Task-run gate bound to the calling task (see TaskRunGate)
     *
     * Outside a task, a slot of the calling thread.
     */
    static const void*& CurrentTaskRunGate() {
        TaskInfo* task = CurrentTaskSlot();
        if (task) {
            return task->run_gate;
        }
        static thread_local const void* host_gate = nullptr;
        return host_gate;
    }

    /**
     * @brief Run every ready task until none is ready
     *
     * @param timeout_ms Unused: the scheduler never waits in real time
     */
    void waitForTasksToReblock(uint32_t timeout_ms = 100) {
        (void)timeout_ms;
        ApiLock lock(*this);
        if (!CurrentTask()) {
            RunUntilIdle();
        }
    }

    /**
     * @brief Event steps since the last reset that hit a scheduler bound:
     * instants with more than kMaxEventsPerInstant events, runs of the ready
     * queue with more than kMaxResumesPerRun resumptions, and host waits
     * that could never end
     */
    uint32_t getReblockTimeoutCount() const {
        return reblock_timeouts_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Reset the counter returned by getReblockTimeoutCount()
     */
    void resetReblockTimeoutCount() {
        reblock_timeouts_.store(0, std::memory_order_relaxed);
    }

    /**
     * @brief Task API calls since the last reset that FreeRTOS rejects or
     * that act on a dangling handle: ResumeTask(nullptr), and SuspendTask(),
     * ResumeTask() or DeleteTask() on a handle that is unknown or whose task
     * function already returned
     */
    uint32_t getInvalidHandleCallCount() const {
        return invalid_handle_calls_.load(std::memory_order_relaxed);
    }

    /**
     * @brief DeleteTask() calls since the last reset that deleted, from
     * another task or thread, a task whose function had not returned
     */
    uint32_t getExternalDeleteCount() const {
        return external_deletes_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Reset the counters returned by getInvalidHandleCallCount() and
     * getExternalDeleteCount()
     */
    void resetTaskMisuseCounters() {
        invalid_handle_calls_.store(0, std::memory_order_relaxed);
        external_deletes_.store(0, std::memory_order_relaxed);
    }

    /**
     * @brief Whether a thread other than the one driving the clock is
     * blocked in a wait that only advanceTime() can end
     *
     * The thread that drives the clock uses this to advance time while a
     * helper thread waits.
     */
    bool HasExternalWait() {
        ApiLock lock(*this);
        for (const ForeignWait* wait : foreign_waits_) {
            if (!wait->timed_out && !wait->satisfied()) {
                return true;
            }
        }
        return false;
    }

   private:
    /// Smallest fiber stack, whatever the requested task stack size
    static constexpr size_t kMinFiberStackBytes = 256 * 1024;
    /// Fiber stack size as a multiple of the requested task stack size
    static constexpr size_t kFiberStackFactor = 4;
    /// Virtual time a suspended task stays parked in ShouldStopOrPause()
    static constexpr uint64_t kSuspendParkMs = 500000;
    /// Virtual time WaitForNotify(MAX_DELAY) waits
    static constexpr uint64_t kNotifyForeverMs = 3600ULL * 1000ULL;
    /// Delay a deep-sleeping task waits in, until the test powers it off
    static constexpr uint32_t kDeepSleepParkMs = 60'000;
    /// Resumptions DeleteTask() grants a task to return from its function
    static constexpr uint32_t kMaxDeleteResumes = 1000;
    /// Longest virtual time a wait of the driving thread may skip at once
    static constexpr uint64_t kMaxHostWaitJumpMs = 24ULL * 3600ULL * 1000ULL;
    /// Size of a node address buffer, terminator included
    static constexpr size_t kNodeAddressSize = 8;
    /// TaskInfo::timed_wait_index of a task without a timed wait
    static constexpr size_t kNotTimed = SIZE_MAX;

    enum class FiberState : uint8_t {
        kReady,      ///< In the ready queue (also before its first run)
        kRunning,    ///< Running, or resuming another task
        kBlocked,    ///< Blocked in an RTOS wait
        kFinished,   ///< Task function returned; stack released
        kAbandoned,  ///< Deleted without returning; never resumed again
    };

    /// Exception-handling state of a fiber (layout of __cxa_eh_globals)
    struct EhGlobals {
        void* caught_exceptions = nullptr;
        unsigned int uncaught_exceptions = 0;
    };

    struct TaskInfo {
        RTOSMock* owner = nullptr;
        uint64_t id = 0;
        std::string name;
        std::string order_key;
        uint32_t stack_size = 0;
        uint32_t priority = 0;
        TaskFunction_t function;
        void* parameters = nullptr;

        // Fiber
        sim::FiberContext context;
        sim::FiberContext* return_context = nullptr;
        sim::FiberStackPool::Stack stack;
        EhGlobals eh;
        FiberState state = FiberState::kReady;
        /// Position in the ready queue while the state is kReady
        ListLinks ready_links;

        // Current wait
        WaitKind wait_kind = WaitKind::kOther;
        /// Queue side the task waits on; the task is linked in it by
        /// wait_links
        WaitList* wait_list = nullptr;
        ListLinks wait_links;
        /// Index in timed_waits_, kNotTimed without a timed wait
        size_t timed_wait_index = kNotTimed;
        uint64_t wait_deadline = 0;
        /// Registration order of the timed wait among equal deadlines and
        /// order keys
        uint64_t wait_seq = 0;
        bool timed_out = false;
        /// The current wait ends when the task is suspended or resumed
        bool wakes_on_suspend = false;

        // Task control
        bool notification_pending = false;
        bool suspended = false;
        bool stop_requested = false;
        bool delay_interrupted = false;
        /// Set once the task function has returned
        bool exited = false;
        /// Stopped by PowerOffNodeTasks(); its handle may still be deleted
        bool powered_off = false;
        /// Deleted while running; destroyed once its function returns
        bool deleted = false;

        // Per-task storage
        char node_address[kNodeAddressSize] = {};
        const void* run_gate = nullptr;

        // Stack usage sampling
        uintptr_t stack_base_addr = 0;
        uint32_t peak_stack_used = 0;
    };

    /// A blocking wait of a thread that does not drive the clock
    struct ForeignWait {
        uint64_t deadline;
        uint64_t seq;
        std::function<bool()> satisfied;
        bool timed_out = false;
    };

    /// Expiry of a timer in the timer heap
    struct TimerExpiry {
        uint64_t time;
        size_t index;
    };

    enum class EventKind { kTask, kForeign, kTimer, kExternal };

    struct Event {
        EventKind kind;
        uint64_t time;
        ForeignWait* foreign = nullptr;
        size_t timer_index = 0;
    };

    /**
     * @brief Serializes calls from different threads
     *
     * Reentrant for the thread that holds it, so tasks (which run on that
     * thread) never take it again.
     */
    class ApiLock {
       public:
        explicit ApiLock(RTOSMock& rtos) : rtos_(rtos) {
            const std::thread::id self = std::this_thread::get_id();
            if (rtos_.lock_owner_.load(std::memory_order_acquire) == self) {
                return;
            }
            rtos_.api_mutex_.lock();
            rtos_.lock_owner_.store(self, std::memory_order_release);
            owns_ = true;
        }

        ~ApiLock() {
            if (!owns_) {
                return;
            }
            const bool notify = !rtos_.foreign_waits_.empty();
            rtos_.lock_owner_.store(std::thread::id(),
                                    std::memory_order_release);
            rtos_.api_mutex_.unlock();
            if (notify) {
                rtos_.foreign_cv_.notify_all();
            }
        }

        ApiLock(const ApiLock&) = delete;
        ApiLock& operator=(const ApiLock&) = delete;

       private:
        RTOSMock& rtos_;
        bool owns_ = false;
    };

    // Fibers

    /**
     * @brief Task running on the calling thread, nullptr outside a task
     */
    [[gnu::noinline]] static TaskInfo*& CurrentTaskSlot() {
        static thread_local TaskInfo* current = nullptr;
        return current;
    }

    static TaskInfo* CurrentTask() { return CurrentTaskSlot(); }

    static EhGlobals* CurrentEhGlobals() {
        return reinterpret_cast<EhGlobals*>(abi::__cxa_get_globals());
    }

    bool AllocateFiber(TaskInfo& task) {
        task.stack = stack_pool_.Acquire(
            std::max(kMinFiberStackBytes, kFiberStackFactor * task.stack_size));
        if (!task.stack.memory) {
            return false;
        }
        task.context.Init(task.stack.usable_low, task.stack.usable_bytes,
                          &FiberEntry, &task);
        return true;
    }

    void ReleaseStack(TaskInfo& task) {
        stack_pool_.Release(task.stack);
        task.stack = {};
    }

    static void FiberEntry(void* task) {
        RunTaskBody(*static_cast<TaskInfo*>(task));
    }

    [[noreturn]] static void RunTaskBody(TaskInfo& task) {
        task.stack_base_addr =
            reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
        try {
            task.function(task.parameters);
        } catch (const TaskTerminationException&) {
            LOG_DEBUG("MOCK: Task '%s' terminated", task.name.c_str());
        } catch (const std::exception& e) {
            LOG_ERROR("Exception in task '%s': %s", task.name.c_str(),
                      e.what());
        } catch (...) {
            LOG_ERROR("Unknown exception in task '%s'", task.name.c_str());
        }
        task.exited = true;
        task.state = FiberState::kFinished;
        sim::FiberContext::Switch(task.context, *task.return_context);
        std::abort();
    }

    /**
     * @brief Run @p task until it blocks, yields or returns
     *
     * The caller may be the thread's own stack or another task. Each fiber
     * keeps its own exception-handling state across switches.
     */
    void Resume(TaskInfo& task) {
        sim::FiberContext resumer;
        TaskInfo* previous = CurrentTaskSlot();
        task.return_context = &resumer;
        task.state = FiberState::kRunning;
        CurrentTaskSlot() = &task;
        EhGlobals* eh = CurrentEhGlobals();
        const EhGlobals resumer_eh = *eh;
        *eh = task.eh;
        sim::FiberContext::Switch(resumer, task.context);
        task.eh = *eh;
        *eh = resumer_eh;
        CurrentTaskSlot() = previous;
        if (task.state == FiberState::kFinished) {
            ReleaseStack(task);
        }
    }

    /**
     * @brief Return from the running task to whoever resumed it
     */
    static void SwitchOut(TaskInfo& task) {
        sim::FiberContext::Switch(task.context, *task.return_context);
    }

    // Intrusive task lists

    static void PushBack(TaskList& list, TaskInfo& task,
                         ListLinks TaskInfo::* links) {
        (task.*links).prev = list.tail;
        (task.*links).next = nullptr;
        if (list.tail) {
            (list.tail->*links).next = &task;
        } else {
            list.head = &task;
        }
        list.tail = &task;
    }

    static void Unlink(TaskList& list, TaskInfo& task,
                       ListLinks TaskInfo::* links) {
        ListLinks& own = task.*links;
        if (own.prev) {
            (own.prev->*links).next = own.next;
        } else {
            list.head = own.next;
        }
        if (own.next) {
            (own.next->*links).prev = own.prev;
        } else {
            list.tail = own.prev;
        }
        own = {};
    }

    // Scheduling

    void MakeReady(TaskInfo* task) {
        task->state = FiberState::kReady;
        PushBack(ready_, *task, &TaskInfo::ready_links);
    }

    /**
     * @brief Block the running task until it is woken or @p deadline passes
     *
     * @return false if the deadline ended the wait
     */
    bool Block(TaskInfo& task, WaitKind kind, uint64_t deadline,
               WaitList* list) {
        task.wait_kind = kind;
        task.timed_out = false;
        if (list) {
            PushBack(*list, task, &TaskInfo::wait_links);
            task.wait_list = list;
        }
        PushTimedWait(task, deadline);
        task.state = FiberState::kBlocked;
        SwitchOut(task);
        task.wakes_on_suspend = false;
        return !task.timed_out;
    }

    /**
     * @brief Remove a blocked task from its wait without readying it
     */
    void CancelWait(TaskInfo& task) {
        if (task.wait_list) {
            Unlink(*task.wait_list, task, &TaskInfo::wait_links);
            task.wait_list = nullptr;
        }
        if (task.timed_wait_index != kNotTimed) {
            RemoveTimedWait(task);
        }
    }

    /**
     * @brief Move a blocked task to the back of the ready queue
     */
    void Wake(TaskInfo& task) {
        if (task.state != FiberState::kBlocked) {
            return;
        }
        CancelWait(task);
        MakeReady(&task);
    }

    void WakeAll(WaitList& list) {
        TaskInfo* task = std::exchange(list, TaskList{}).head;
        while (task) {
            TaskInfo* next = task->wait_links.next;
            task->wait_links = {};
            task->wait_list = nullptr;
            Wake(*task);
            task = next;
        }
    }

    /**
     * @brief Take a task out of the ready queue or its wait, so that the
     * caller can resume it directly
     */
    void Detach(TaskInfo& task) {
        if (task.state == FiberState::kReady) {
            Unlink(ready_, task, &TaskInfo::ready_links);
        } else if (task.state == FiberState::kBlocked) {
            CancelWait(task);
        }
    }

    /**
     * @brief Run ready tasks in FIFO order until none is ready
     */
    void RunUntilIdle() {
        uint32_t resumes = 0;
        while (ready_.head) {
            TaskInfo* task = ready_.head;
            Unlink(ready_, *task, &TaskInfo::ready_links);
            Resume(*task);
            if (task->state == FiberState::kFinished && task->deleted) {
                Destroy(task);
            }
            if (++resumes > kMaxResumesPerRun) {
                reblock_timeouts_.fetch_add(1, std::memory_order_relaxed);
                LOG_ERROR(
                    "MOCK: tasks still ready after %u resumptions at virtual "
                    "time %llu ms",
                    kMaxResumesPerRun, (unsigned long long)NowMs());
                return;
            }
        }
    }

    void Destroy(TaskInfo* task) {
        Detach(*task);
        ReleaseStack(*task);
        live_tasks_.erase(task);
        tasks_.erase(task->id);
    }

    void RequestStop(TaskInfo& task) {
        task.stop_requested = true;
        task.delay_interrupted = true;
        task.suspended = false;
    }

    TaskInfo* FindTask(TaskHandle_t handle) {
        auto* task = static_cast<TaskInfo*>(handle);
        return live_tasks_.count(task) != 0 ? task : nullptr;
    }

    static void SetNotificationPending(TaskInfo& task) {
        task.notification_pending = true;
        if (task.state == FiberState::kBlocked &&
            task.wait_kind == WaitKind::kNotify && !task.suspended) {
            task.owner->Wake(task);
        }
    }

    // Timed waits: a binary min-heap of the blocked tasks, each of which
    // knows its index in it

    static bool EndsBefore(const TaskInfo& a, const TaskInfo& b) {
        if (a.wait_deadline != b.wait_deadline) {
            return a.wait_deadline < b.wait_deadline;
        }
        if (a.order_key != b.order_key) {
            return a.order_key < b.order_key;
        }
        return a.wait_seq < b.wait_seq;
    }

    void PushTimedWait(TaskInfo& task, uint64_t deadline) {
        task.wait_deadline = deadline;
        task.wait_seq = ++next_wait_seq_;
        task.timed_wait_index = timed_waits_.size();
        timed_waits_.push_back(&task);
        SiftUp(task.timed_wait_index);
    }

    void RemoveTimedWait(TaskInfo& task) {
        const size_t index = task.timed_wait_index;
        TaskInfo* last = timed_waits_.back();
        timed_waits_.pop_back();
        task.timed_wait_index = kNotTimed;
        if (last == &task) {
            return;
        }
        PlaceTimedWait(index, last);
        SiftUp(index);
        SiftDown(last->timed_wait_index);
    }

    void PlaceTimedWait(size_t index, TaskInfo* task) {
        timed_waits_[index] = task;
        task->timed_wait_index = index;
    }

    void SiftUp(size_t index) {
        TaskInfo* task = timed_waits_[index];
        while (index > 0) {
            const size_t parent = (index - 1) / 2;
            if (!EndsBefore(*task, *timed_waits_[parent])) {
                break;
            }
            PlaceTimedWait(index, timed_waits_[parent]);
            index = parent;
        }
        PlaceTimedWait(index, task);
    }

    void SiftDown(size_t index) {
        TaskInfo* task = timed_waits_[index];
        const size_t size = timed_waits_.size();
        while (true) {
            size_t child = 2 * index + 1;
            if (child >= size) {
                break;
            }
            if (child + 1 < size &&
                EndsBefore(*timed_waits_[child + 1], *timed_waits_[child])) {
                ++child;
            }
            if (!EndsBefore(*timed_waits_[child], *task)) {
                break;
            }
            PlaceTimedWait(index, timed_waits_[child]);
            index = child;
        }
        PlaceTimedWait(index, task);
    }

    // Timers: a min-heap of (expiry, timer index); entries of stopped or
    // re-armed timers are dropped when they reach the top

    void PushTimerExpiry(size_t index) {
        timer_expiries_.push_back(
            TimerExpiry{timer_callbacks_[index].expiryTime, index});
        std::push_heap(timer_expiries_.begin(), timer_expiries_.end(),
                       ExpiresLater);
    }

    static bool ExpiresLater(const TimerExpiry& a, const TimerExpiry& b) {
        if (a.time != b.time) {
            return a.time > b.time;
        }
        return a.index > b.index;
    }

    void PopTimerExpiry() {
        std::pop_heap(timer_expiries_.begin(), timer_expiries_.end(),
                      ExpiresLater);
        timer_expiries_.pop_back();
    }

    /**
     * @brief Index of the active timer that expires first (the lowest index
     * among equal expiry times)
     */
    std::optional<size_t> NextTimer() {
        while (!timer_expiries_.empty()) {
            const TimerExpiry& top = timer_expiries_.front();
            const TimerCallback& timer = timer_callbacks_[top.index];
            if (timer.active && timer.expiryTime == top.time) {
                return top.index;
            }
            PopTimerExpiry();
        }
        return std::nullopt;
    }

    // Events

    /**
     * @brief Earliest pending event: task waits precede waits of other
     * threads, which precede timers, which precede @p source events
     */
    std::optional<Event> FindNextEvent(VirtualEventSource* source) {
        std::optional<uint64_t> external_time =
            source ? source->NextEventTime() : std::nullopt;

        std::optional<Event> best;
        if (!timed_waits_.empty()) {
            best = Event{EventKind::kTask, timed_waits_.front()->wait_deadline};
        }
        ForeignWait* foreign = nullptr;
        for (ForeignWait* wait : foreign_waits_) {
            if (wait->timed_out || wait->satisfied()) {
                continue;
            }
            if (!foreign || wait->deadline < foreign->deadline ||
                (wait->deadline == foreign->deadline &&
                 wait->seq < foreign->seq)) {
                foreign = wait;
            }
        }
        if (foreign && (!best || foreign->deadline < best->time)) {
            best = Event{EventKind::kForeign, foreign->deadline, foreign};
        }
        std::optional<size_t> timer = NextTimer();
        if (timer &&
            (!best || timer_callbacks_[*timer].expiryTime < best->time)) {
            best = Event{EventKind::kTimer, timer_callbacks_[*timer].expiryTime,
                         nullptr, *timer};
        }
        if (external_time && (!best || *external_time < best->time)) {
            best = Event{EventKind::kExternal, *external_time};
        }
        return best;
    }

    void ProcessEvent(const Event& event, VirtualEventSource* source) {
        switch (event.kind) {
            case EventKind::kTask: {
                TaskInfo* task = timed_waits_.front();
                task->timed_out = true;
                Wake(*task);
                break;
            }
            case EventKind::kForeign:
                event.foreign->timed_out = true;
                break;
            case EventKind::kTimer: {
                PopTimerExpiry();
                TimerCallback& timer = timer_callbacks_[event.timer_index];
                std::function<void()> callback = timer.callback;
                if (timer.period > 0) {
                    timer.expiryTime += timer.period;
                    PushTimerExpiry(event.timer_index);
                } else {
                    timer.active = false;
                }
                if (callback) {
                    callback();
                }
                break;
            }
            case EventKind::kExternal:
                source->ProcessNextEvent(event.time);
                break;
        }
    }

    // Waits outside a task

    /**
     * @brief delay() of a caller that is not a task
     *
     * The thread that drives the clock runs the tasks meanwhile: in real time
     * for @p ms, in virtual time until no task is ready, without moving the
     * clock. Any other thread sleeps @p ms of real time.
     */
    void DelayOutsideTask(uint32_t ms) {
        {
            ApiLock lock(*this);
            if (IsDriverThread()) {
                if (getTimeMode() == TimeMode::kVirtualTime) {
                    RunUntilIdle();
                } else {
                    DriveUntil(NowMs() + ms, [] { return false; });
                }
                return;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }

    bool IsDriverThread() const {
        return driver_thread_.load(std::memory_order_acquire) ==
               std::this_thread::get_id();
    }

    /**
     * @brief Block a caller that is not a task until @p satisfied holds or
     * @p deadline passes
     */
    template <typename Predicate>
    bool WaitAsHost(uint64_t deadline, Predicate satisfied) {
        if (IsDriverThread()) {
            return DriveUntil(deadline, satisfied);
        }
        return WaitForDriver(deadline, satisfied);
    }

    /**
     * @brief Wait of the thread that drives the clock: run the scheduler
     * until @p satisfied holds or @p deadline passes
     *
     * In virtual time, task and timer events up to @p deadline are processed
     * as advanceTime() would, without external events; with nothing left to
     * process the clock jumps to @p deadline. In real time, due events are
     * processed while the thread sleeps until the next one.
     */
    template <typename Predicate>
    bool DriveUntil(uint64_t deadline, Predicate satisfied) {
        while (true) {
            RunUntilIdle();
            if (satisfied()) {
                return true;
            }
            const uint64_t now = NowMs();
            if (now >= deadline) {
                return false;
            }
            std::optional<Event> event = FindNextEvent(nullptr);
            if (getTimeMode() == TimeMode::kVirtualTime) {
                if (event && event->time <= deadline) {
                    SetVirtualTime(std::max(event->time, now));
                    ProcessEvent(*event, nullptr);
                    continue;
                }
                if (deadline - now > kMaxHostWaitJumpMs) {
                    reblock_timeouts_.fetch_add(1, std::memory_order_relaxed);
                    LOG_ERROR(
                        "MOCK: wait outside a task can never end at virtual "
                        "time %llu ms",
                        (unsigned long long)now);
                    return false;
                }
                SetVirtualTime(deadline);
                continue;
            }
            if (event && event->time <= now) {
                ProcessEvent(*event, nullptr);
                continue;
            }
            uint64_t wake = deadline;
            if (event) {
                wake = std::min(wake, event->time);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(
                std::min<uint64_t>(wake - now, kRealTimePollMs)));
        }
    }

    /**
     * @brief Wait of a thread that does not drive the clock: release the
     * lock until advanceTime() satisfies the wait or reaches @p deadline
     */
    template <typename Predicate>
    bool WaitForDriver(uint64_t deadline, Predicate satisfied) {
        ForeignWait wait{deadline, ++next_wait_seq_, satisfied};
        foreign_waits_.push_back(&wait);
        const std::thread::id self = std::this_thread::get_id();
        std::unique_lock<std::mutex> lock(api_mutex_, std::adopt_lock);
        while (!satisfied() && !wait.timed_out && NowMs() < deadline) {
            lock_owner_.store(std::thread::id(), std::memory_order_release);
            if (getTimeMode() == TimeMode::kVirtualTime) {
                foreign_cv_.wait(lock);
            } else {
                foreign_cv_.wait_for(
                    lock, std::chrono::milliseconds(kRealTimePollMs));
            }
            lock_owner_.store(self, std::memory_order_release);
        }
        lock.release();
        foreign_waits_.remove(&wait);
        return satisfied();
    }

    // Clocks

    static uint64_t SteadyMs() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    uint64_t NowMs() const {
        return getTimeMode() == TimeMode::kVirtualTime
                   ? virtual_time_ms_.load(std::memory_order_acquire)
                   : SteadyMs();
    }

    void SetVirtualTime(uint64_t time_ms) {
        virtual_time_ms_.store(time_ms, std::memory_order_release);
    }

    int32_t SleepClockErrorOfCurrentNode() {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        auto it = sleep_clock_errors_ppm_.find(GetCurrentTaskNodeAddress());
        return it == sleep_clock_errors_ppm_.end() ? 0 : it->second;
    }

    uint32_t LightSleepWakeOfCurrentNode() {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        auto it = light_sleep_wake_after_ms_.find(GetCurrentTaskNodeAddress());
        return it == light_sleep_wake_after_ms_.end() ? 0 : it->second;
    }

    // Per-task identity

    static char* CurrentNodeAddressBuffer() {
        TaskInfo* task = CurrentTaskSlot();
        if (task) {
            return task->node_address;
        }
        static thread_local char host_address[kNodeAddressSize] = {};
        return host_address;
    }

    static const char* CurrentNodeAddress() {
        return CurrentNodeAddressBuffer();
    }

    /**
     * @brief Key of the random stream used by the caller
     */
    static std::string RandomStreamKey() {
        const char* address = CurrentNodeAddress();
        if (address[0] != '\0') {
            return std::string("node:") + address;
        }
        const TaskInfo* task = CurrentTask();
        if (task == nullptr) {
            return "<host>";
        }
        return "task:" + task->name;
    }

    /**
     * @brief FNV-1a hash of a random stream key
     */
    static uint32_t HashStreamKey(const std::string& key) {
        uint32_t hash = 2166136261u;
        for (char c : key) {
            hash ^= static_cast<uint8_t>(c);
            hash *= 16777619u;
        }
        return hash;
    }

    // Diagnostics

    /**
     * @brief Count a misuse of an existing task's handle: any call on a task
     * whose function returned, and a delete by another task or thread of a
     * task that is still running. Tasks stopped by PowerOffNodeTasks() are
     * exempt.
     */
    void CountTaskHandleUse(const TaskInfo& task, bool is_delete) {
        if (task.powered_off) {
            return;
        }
        if (task.exited) {
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
        } else if (is_delete && &task != CurrentTask()) {
            external_deletes_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    static uint32_t ComputeFreeStackBytes(const TaskInfo& task) {
        if (task.stack_size == 0) {
            return 0;
        }
        if (task.peak_stack_used == 0) {
            return task.stack_size;
        }
        return task.peak_stack_used >= task.stack_size
                   ? 0u
                   : task.stack_size - task.peak_stack_used;
    }

    /**
     * @brief Record the stack depth of the calling task and abort once it
     * reaches the task's configured stack size
     */
    static void SampleStackUsage(TaskInfo& task, uintptr_t current_frame) {
        if (task.stack_base_addr == 0 ||
            current_frame >= task.stack_base_addr) {
            return;
        }
        const auto used =
            static_cast<uint32_t>(task.stack_base_addr - current_frame);
        task.peak_stack_used = std::max(task.peak_stack_used, used);
        if (task.stack_size > 0 && used >= task.stack_size) {
            std::fprintf(stderr,
                         "\n*** MOCK STACK OVERFLOW: task '%s' used %u "
                         "bytes, budget=%u ***\n",
                         task.name.c_str(), used, task.stack_size);
            std::abort();
        }
    }

    /// Real-time sleep bound of a wait in real-time mode
    static constexpr uint64_t kRealTimePollMs = 10;

    // Clock state
    std::atomic<TimeMode> time_mode_{TimeMode::kRealTime};
    std::atomic<uint64_t> virtual_time_ms_{0};
    /// Thread that drives the clock: its waits run the scheduler
    std::atomic<std::thread::id> driver_thread_;

    // Cross-thread serialization
    std::mutex api_mutex_;
    std::atomic<std::thread::id> lock_owner_{};
    std::condition_variable foreign_cv_;
    std::list<ForeignWait*> foreign_waits_;

    // Scheduler state (guarded by api_mutex_)
    std::map<uint64_t, std::unique_ptr<TaskInfo>> tasks_;
    std::unordered_set<TaskInfo*> live_tasks_;
    sim::FiberStackPool stack_pool_;
    TaskList ready_;
    /// Blocked tasks with a deadline, a binary min-heap by EndsBefore()
    std::vector<TaskInfo*> timed_waits_;
    uint64_t next_task_id_ = 0;
    uint64_t next_wait_seq_ = 0;
    std::vector<TimerCallback> timer_callbacks_;
    std::vector<TimerExpiry> timer_expiries_;
    /// Tasks created per (creator node address, task name)
    std::map<std::string, uint32_t> task_name_counts_;

    // Per-node clocks and deep sleep (guarded by node_clock_mutex_)
    std::mutex node_clock_mutex_;
    std::vector<DeepSleepRequest> deep_sleep_requests_;
    std::map<std::string, int64_t> persistent_clock_offsets_us_;
    std::map<std::string, uint32_t> node_tick_offsets_ms_;
    /// Clock of each light-sleeping node, which stands still
    std::map<std::string, uint32_t> frozen_ticks_ms_;
    std::map<std::string, int32_t> sleep_clock_errors_ppm_;
    /// Longest time each node light-sleeps, 0 for no limit
    std::map<std::string, uint32_t> light_sleep_wake_after_ms_;
    /// Fast path of getTickCount() while no node has a tick offset or sleeps
    std::atomic<bool> has_node_tick_offsets_{false};

    std::vector<void (*)()> registered_isrs_;
    std::mutex isr_mutex_;

    // PRNG for GetRandom()
    uint32_t prng_seed_ = kDefaultRandomSeed;
    std::map<std::string, std::mt19937> prng_streams_;
    std::uniform_int_distribution<uint32_t> prng_distribution_;
    std::mutex prng_mutex_;

    std::atomic<uint32_t> reblock_timeouts_{0};
    std::atomic<uint32_t> invalid_handle_calls_{0};
    std::atomic<uint32_t> external_deletes_{0};
};

}  // namespace os

/**
 * @brief Provides access to the RTOS singleton instance
 * @return Reference to the RTOS singleton instance
 */
[[maybe_unused]] static os::RTOS& GetRTOS() {
    return os::RTOS::instance();
}

}  // namespace loramesher

#endif  // LORAMESHER_BUILD_NATIVE && LORAMESHER_RTOS_SIM
