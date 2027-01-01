/**
 * @file os/rtos_mock.hpp
 * @brief Mock RTOS implementation compatible with FreeRTOS task style
 */
#pragma once

#include "config/system_config.hpp"

#ifdef LORAMESHER_BUILD_NATIVE

// Provide __lsan_ignore_object only when AddressSanitizer (which includes LSan)
// is active. Without -fsanitize=address the sanitizer runtime is not linked, so
// the function would be an undefined reference. Fall back to a no-op otherwise.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/lsan_interface.h>
#else
#define __lsan_ignore_object(p) ((void)(p))
#endif
#elif defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#else
#define __lsan_ignore_object(p) ((void)(p))
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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
 * @brief Mock implementation of RTOS interface compatible with FreeRTOS style tasks
 */
class RTOSMock : public RTOS {
   private:
    struct TaskInfo;  // Forward declaration

   public:
    /// Virtual time value (ms) set whenever the mock switches to virtual time
    static constexpr uint64_t kVirtualEpochMs = 1'000'000;

    /// Seed of the GetRandom() generators until SeedRandom() is called
    static constexpr uint32_t kDefaultRandomSeed = 42;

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

    /// Budget for woken tasks to block again before a step is reported as
    /// a reblock timeout, in milliseconds of processor time of the test
    /// program
    static constexpr uint32_t kReblockTimeoutMs = 1000;

    /// How many times the budget may pass on the wall clock before a step
    /// is reported although the program did not use its processor time: a
    /// task that waits on something outside the mock never uses it
    static constexpr uint32_t kReblockStallFactor = 10;

    /// Upper bound of events processed at one virtual instant; exceeding it
    /// means some task re-arms a zero-length wait forever
    static constexpr uint32_t kMaxEventsPerInstant = 100000;

    /**
     * @brief Enum defining time modes available in the RTOS mock
     */
    enum class TimeMode {
        kRealTime,    ///< Use system real-time clock
        kVirtualTime  ///< Use virtual time that can be manually advanced
    };

    /**
     * @brief Constructor initializes with real-time mode by default
     */
    RTOSMock()
        : timeMode_(TimeMode::kRealTime),
          virtualTimeMs_(0),
          timeMutex_(),
          waiters_(),
          timerCallbacks_() {}

    /**
     * @brief Sets the time mode for the RTOS mock
     * 
     * @param mode The time mode to use (real or virtual)
     */
    void setTimeMode(TimeMode mode) {
        uint64_t debug_time = 0;
        int debug_case = 0;  // 1 = to-real, 2 = to-virtual

        {
            std::lock_guard<std::mutex> lock(timeMutex_);

            // If switching to real time, sync the virtual time with real time
            if (mode == TimeMode::kRealTime &&
                timeMode_ == TimeMode::kVirtualTime) {
                auto now = std::chrono::steady_clock::now();
                virtualTimeMs_ =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        now.time_since_epoch())
                        .count();
                virtualTimeMsAtomic_.store(virtualTimeMs_,
                                           std::memory_order_release);
                debug_time = virtualTimeMs_;
                debug_case = 1;
            }
            // Virtual time always starts at the same fixed epoch
            else if (mode == TimeMode::kVirtualTime &&
                     timeMode_ == TimeMode::kRealTime) {
                ResetNodeClocks();
                virtualTimeMs_ = kVirtualEpochMs;
                virtualTimeMsAtomic_.store(virtualTimeMs_,
                                           std::memory_order_release);
                debug_time = virtualTimeMs_;
                debug_case = 2;
            }

            timeMode_ = mode;
        }  // timeMutex_ released here

        // Log AFTER releasing timeMutex_ to avoid M1→M2 lock-order inversion.
        if (debug_case == 1) {
            LOG_DEBUG(
                "MOCK: Switching to real time mode, synced virtual time to "
                "%llu ms",
                (unsigned long long)debug_time);
        } else if (debug_case == 2) {
            LOG_DEBUG(
                "MOCK: Switching to virtual time mode, initialized to %llu ms",
                (unsigned long long)debug_time);
        }
    }

    /**
     * @brief Gets the current time mode
     * 
     * @return Current time mode (real or virtual)
     */
    TimeMode getTimeMode() const { return timeMode_; }

    /**
     * @brief Advances the virtual time by the specified number of milliseconds
     *
     * Only has an effect in virtual time mode. Time advances event by event:
     * the clock jumps to the earliest pending deadline (task wait, timer, or
     * @p source event), that single event is processed, and the call waits for
     * every task to block again before looking for the next event. Events at
     * the same instant are processed task wake-ups first (ordered by task key),
     * then timers, then @p source events. Tasks therefore observe their exact
     * deadlines regardless of @p ms, and tasks due at the same instant never
     * run concurrently. An instant with more than kMaxEventsPerInstant events
     * is counted as a reblock timeout and ends the call at that instant, so no
     * later deadline is skipped.
     *
     * @param ms Number of milliseconds to advance
     * @param source Optional external event source interleaved with task
     *        wake-ups
     * @return The new virtual time value in milliseconds
     */
    uint64_t advanceTime(uint32_t ms, VirtualEventSource* source = nullptr) {
        if (timeMode_ != TimeMode::kVirtualTime) {
            LOG_WARNING("MOCK: Cannot advance time in real-time mode");
            return getTickCount();
        }

        // Work triggered from outside advanceTime (e.g. the test thread sending
        // to a queue or starting a task) must settle before the next event.
        waitForTasksToReblock(kReblockTimeoutMs);

        const uint64_t target =
            virtualTimeMsAtomic_.load(std::memory_order_acquire) + ms;
        uint64_t instant = 0;
        uint32_t events_at_instant = 0;

        while (true) {
            std::optional<uint64_t> external_time =
                source ? source->NextEventTime() : std::nullopt;

            enum class EventKind { kNone, kWaiter, kTimer, kExternal };
            EventKind kind = EventKind::kNone;
            uint64_t event_time = 0;
            std::function<void()> timer_callback;
            {
                std::lock_guard<std::mutex> lock(timeMutex_);
                auto waiter_it = FindEarliestWaiterLocked();
                auto timer_it = FindEarliestTimerLocked();

                if (waiter_it != waiters_.end()) {
                    kind = EventKind::kWaiter;
                    event_time = waiter_it->second.deadline;
                }
                if (timer_it != timerCallbacks_.end() &&
                    (kind == EventKind::kNone ||
                     timer_it->expiryTime < event_time)) {
                    kind = EventKind::kTimer;
                    event_time = timer_it->expiryTime;
                }
                if (external_time &&
                    (kind == EventKind::kNone || *external_time < event_time)) {
                    kind = EventKind::kExternal;
                    event_time = *external_time;
                }
                if (kind == EventKind::kNone || event_time > target) {
                    break;
                }

                SetVirtualTimeLocked(std::max(event_time, virtualTimeMs_));

                if (kind == EventKind::kWaiter) {
                    WakeWaiterLocked(waiter_it);
                } else if (kind == EventKind::kTimer) {
                    timer_callback = timer_it->callback;
                    if (timer_it->period > 0) {
                        timer_it->expiryTime += timer_it->period;
                    } else {
                        timer_it->active = false;
                    }
                }
            }

            if (kind == EventKind::kTimer && timer_callback) {
                timer_callback();
            } else if (kind == EventKind::kExternal) {
                source->ProcessNextEvent(event_time);
            }

            waitForTasksToReblock(kReblockTimeoutMs);
            CheckWatchdog();

            if (event_time != instant) {
                instant = event_time;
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

        {
            std::lock_guard<std::mutex> lock(timeMutex_);
            if (target > virtualTimeMs_) {
                SetVirtualTimeLocked(target);
            }
        }
        CheckWatchdog();
        return target;
    }

    /**
     * @brief Gets the current virtual time value
     * 
     * @return Current virtual time in milliseconds
     */
    uint64_t getVirtualTime() const {
        return virtualTimeMsAtomic_.load(std::memory_order_acquire);
    }

    /**
     * @brief Creates a new task in the RTOS mock
     * 
     * This implementation is compatible with both FreeRTOS-style tasks that contain
     * their own infinite loops and simpler functions that perform a single operation.
     * 
     * @param taskFunction Function to be executed by the task
     * @param name Name of the task
     * @param stackSize Stack size for the task (unused in mock)
     * @param parameters Parameters to pass to the task function
     * @param priority Task priority (unused in mock)
     * @param taskHandle Pointer to store the task handle
     * @return true if task creation was successful
     */
    bool CreateTask(TaskFunction_t taskFunction, const char* name,
                    uint32_t stackSize, void* parameters, uint32_t priority,
                    TaskHandle_t* taskHandle) override {

        LOG_DEBUG("MOCK: Creating task '%s' with stack size %u and priority %u",
                  name, stackSize, priority);

        // Store parameters in a shared_ptr to ensure it stays alive for the lambda
        std::shared_ptr<void*> shared_params =
            std::make_shared<void*>(parameters);
        std::string task_name = name ? name : "unnamed";

        // Create exit signal BEFORE thread starts so the lambda can capture it
        auto exit_signal = std::make_shared<std::promise<void>>();
        auto exit_future = exit_signal->get_future().share();

        // Start-gate: block the task thread until it is registered in
        // tasks_, then hand it the address of its own entry
        auto ready_signal = std::make_shared<std::promise<TaskInfo*>>();
        auto ready_future = ready_signal->get_future().share();

        auto* thread = new std::thread([taskFunction, shared_params, task_name,
                                        exit_signal = std::move(exit_signal),
                                        ready_future, this]() mutable {
            // Wait until this task is registered in tasks_ and keep the
            // address of its entry in thread-local storage. Every call the
            // task makes on itself goes through this pointer.
            GetThreadLocalTaskInfo() = ready_future.get();

            // Capture this task's stack base address now (just before the
            // user's task function runs). __builtin_frame_address(0) returns
            // the current function's frame pointer; on downward-growing stacks
            // (x86_64, ARM, AArch64) every nested frame has a smaller address.
            if (TaskInfo* my_info = GetThreadLocalTaskInfo()) {
                my_info->stack_base_addr.store(
                    reinterpret_cast<uintptr_t>(__builtin_frame_address(0)),
                    std::memory_order_relaxed);
            }

#if LORAMESHER_HAS_EXCEPTIONS
            try {
                // Call the user's task function with the captured parameters
                taskFunction(*shared_params);
            } catch (const std::exception& e) {
                LOG_ERROR("Exception in task '%s': %s", task_name.c_str(),
                          e.what());
            } catch (...) {
                LOG_ERROR("Unknown exception in task '%s'", task_name.c_str());
            }
#else
            (void)task_name;
            taskFunction(*shared_params);
#endif
            if (TaskInfo* my_info = GetThreadLocalTaskInfo()) {
                ForgetWatchdogTask(my_info);
                my_info->exited.store(true, std::memory_order_release);
            }
            NotifyReblockWaiter();
            GetThreadLocalTaskInfo() = nullptr;  // clear before signaling exit
            exit_signal->set_value();  // signal DeleteTask() we're done
        });

        // Tasks are ordered by the node address of the creating thread, the
        // task name and a per-(address, name) counter, all independent of
        // thread scheduling.
        std::string order_base =
            std::string(getThreadLocalNodeAddress()) + "/" + task_name;

        // Store task information
        TaskInfo* registered_info = nullptr;
        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);
            ReapDetachedTasksLocked();

            // Initialize the TaskInfo directly in the map to avoid copy assignment
            auto& task_info = tasks_[thread];
            task_info.name = task_name;
            uint32_t index = task_name_counts_[order_base]++;
            char suffix[16];
            snprintf(suffix, sizeof(suffix), "#%010u", index);
            task_info.order_key = order_base + suffix;
            task_info.stack_size = stackSize;
            task_info.priority = priority;
            task_info.stack_watermark = 0;
            task_info.notification_pending.store(false,
                                                 std::memory_order_relaxed);
            task_info.suspended = false;
            task_info.stop_requested.store(false, std::memory_order_relaxed);
            task_info.exit_future = exit_future;
            registered_info = &task_info;
        }

        if (taskHandle) {
            *taskHandle = thread;
        }

        // Unblock the task thread now that registration is complete
        ready_signal->set_value(registered_info);

        return true;
    }

    /**
     * @brief Deletes a task and cleans up resources
     * 
     * This implementation properly handles deleting suspended tasks by resuming them
     * and requesting termination through the TaskControl mechanism.
     * 
     * @param taskHandle Handle to the task to be deleted
     */
    void DeleteTask(TaskHandle_t taskHandle) override {
        if (!taskHandle)
            return;

        auto* thread = static_cast<std::thread*>(taskHandle);
        std::string task_name = "unknown";
        bool was_suspended = false;
        bool detached = false;
        TaskInfo* task_info = nullptr;

        // Get thread information
        bool task_not_found = false;
        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);
            auto it = tasks_.find(thread);
            if (it != tasks_.end()) {
                task_name = it->second.name;
                was_suspended = it->second.suspended;
                task_info = &(it->second);
                CountTaskHandleUse(it->second, /*is_delete=*/true);

                // Set the stop flag first, before changing suspended state
                // Use release ordering to ensure all previous writes are visible
                it->second.stop_requested.store(true,
                                                std::memory_order_release);

                // Set delay interruption flag to wake up any delay() calls
                it->second.delay_interrupted.store(true,
                                                   std::memory_order_release);

                // If task is suspended, resume it so it can process the stop request
                if (was_suspended) {
                    // LOG_DEBUG(
                    //     "MOCK: Resuming suspended task '%s' before deletion",
                    //     task_name.c_str());
                    it->second.suspended = false;
                }
            } else {
                task_not_found = true;
            }
        }
        if (task_not_found) {
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
            LOG_WARNING("MOCK: Task handle %p not found in tasks map",
                        taskHandle);
            return;
        }

        // Notify the task to wake up - do this outside the tasksMutex_ lock to prevent deadlock
        if (task_info) {
            WakeTaskToStop(*task_info);
        }

        // Give the task a moment to exit gracefully
        std::this_thread::yield();

        // Wait for the thread to finish. A task that does not honour the
        // stop request in time is detached; its state is kept until it
        // exits.
        if (thread->joinable()) {
            auto status = task_info->exit_future.wait_for(
                std::chrono::milliseconds(2000));
            if (status == std::future_status::ready) {
                thread->join();
                if (task_joined_hook_) {
                    task_joined_hook_();
                }
            } else {
                LOG_WARNING(
                    "MOCK: Task '%s' did not exit cleanly within timeout",
                    task_name.c_str());
                if (thread->joinable()) {
                    thread->detach();
                    detached = true;
                }
            }
        }

        // Clean up resources
        ForgetWatchdogTask(task_info);
        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);
            auto node = tasks_.extract(thread);
            if (detached && !node.empty()) {
                detached_tasks_.push_back(std::move(node));
            }
            ReapDetachedTasksLocked();
        }

        delete thread;
        LOG_DEBUG("MOCK: Task '%s' deleted", task_name.c_str());
    }

    /**
     * @brief Stop every task of a node at once, as a power cut does
     *
     * Each task sees a stop request wherever it is: a delay unwinds the task
     * and a wait returns an error. The tasks exit without being joined; their
     * handles stay valid for DeleteTask(), which does not count them as
     * misuse.
     *
     * @param node_address Node address as passed to
     *        SetCurrentTaskNodeAddress() (e.g. "0x1001")
     */
    void PowerOffNodeTasks(const std::string& node_address) {
        std::vector<TaskInfo*> targets;
        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);
            for (auto& [thread_ptr, task_info] : tasks_) {
                if (node_address == task_info.node_address) {
                    task_info.powered_off.store(true,
                                                std::memory_order_release);
                    task_info.delay_interrupted.store(
                        true, std::memory_order_release);
                    targets.push_back(&task_info);
                }
            }
        }
        for (TaskInfo* task_info : targets) {
            ForgetWatchdogTask(task_info);
        }
        {
            std::lock_guard<std::mutex> lock(watchdog_mutex_);
            watchdog_paused_nodes_.erase(node_address);
        }
        for (TaskInfo* task_info : targets) {
            WakeTaskToStop(*task_info);
        }
    }

    /**
     * @brief Release the state of detached tasks whose thread has exited;
     * caller holds tasksMutex_
     */
    void ReapDetachedTasksLocked() {
        detached_tasks_.remove_if([](const auto& node) {
            return node.mapped().exit_future.wait_for(
                       std::chrono::seconds(0)) == std::future_status::ready;
        });
    }

    /**
     * @brief Suspends a task's execution with confirmation
     * @param taskHandle Handle to the task to be suspended
     * @return true if task was successfully suspended, false otherwise
     */
    bool SuspendTask(TaskHandle_t taskHandle) override {
        std::string task_name = "current";
        TaskInfo* task_info = nullptr;

        if (taskHandle) {
            auto* thread = static_cast<std::thread*>(taskHandle);

            bool task_not_found = false;
            {
                std::lock_guard<std::timed_mutex> lock(tasksMutex_);
                auto it = tasks_.find(thread);
                if (it != tasks_.end()) {
                    task_name = it->second.name;
                    task_info = &(it->second);
                    CountTaskHandleUse(it->second, /*is_delete=*/false);
                } else {
                    task_not_found = true;
                }
            }
            if (task_not_found) {
                invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
                LOG_WARNING("MOCK: Task handle %p not found for suspension",
                            taskHandle);
                return false;
            }
        } else {
            task_info = GetThreadLocalTaskInfo();
            if (task_info) {
                task_name = task_info->name;
            }
        }

        if (!task_info) {
            LOG_WARNING(
                "MOCK: The calling thread is not a task, nothing to suspend");
            return false;
        }

        LOG_DEBUG("MOCK: Suspending task '%s'", task_name.c_str());

        // Set up confirmation mechanism
        bool already_suspended = false;
        {
            std::unique_lock<std::mutex> lock(task_info->mutex);

            // If already suspended, nothing to do
            if (task_info->suspended) {
                already_suspended = true;
            } else {
                // Set suspended state and prepare for acknowledgment
                task_info->suspended = true;
                task_info->suspension_acknowledged = false;
                task_info->cv.notify_all();
                task_info->notify_cv.notify_all();
            }
        }  // task_info->mutex released before logging
        if (!already_suspended) {
            tasks_blocked_cv_.notify_all();
        }
        if (already_suspended) {
            LOG_DEBUG("MOCK: Task '%s' is already suspended",
                      task_name.c_str());
            return true;
        }
        LOG_DEBUG("MOCK: Set suspended flag for task '%s'", task_name.c_str());

        // CRITICAL FIX: Notify ALL condition variables the task might be waiting on
        task_info->cv.notify_all();  // For ShouldStopOrPause
        task_info->notify_cv
            .notify_all();  // For WaitForNotify - THIS WAS MISSING!
        task_info->suspend_ack_cv.notify_all();  // For suspend acknowledgment
        task_info->resume_ack_cv.notify_all();   // For resume acknowledgment

        // CRITICAL: Notify all queue condition variables the task is waiting on
        {
            std::lock_guard<std::mutex> lock(task_info->mutex);
            for (auto* queue_cv : task_info->waiting_on_queue_cvs) {
                if (queue_cv) {
                    queue_cv->notify_all();  // For ReceiveFromQueue calls
                }
            }
        }

        LOG_DEBUG(
            "MOCK: Notified all condition variables for task '%s' suspension",
            task_name.c_str());

        // For self-suspension (current task), we don't need to wait for acknowledgment
        if (!taskHandle || task_info == GetThreadLocalTaskInfo()) {
            LOG_DEBUG("MOCK: Self-suspension of task '%s'", task_name.c_str());
            return true;
        }

        // A task blocked in a virtual-time wait acknowledges at its next
        // ShouldStopOrPause(), after that wait ends; waiting for it here would
        // stall on a clock this thread may be the one to advance.
        if (HasIdleWait(task_info)) {
            return true;
        }

        // Wait for the task to acknowledge it's suspended
        // This happens when the task calls ShouldStopOrPause()
        bool acknowledged;
        {
            std::unique_lock<std::mutex> lock(task_info->mutex);
            acknowledged = task_info->suspend_ack_cv.wait_for(
                lock, std::chrono::milliseconds(kSuspendAckTimeoutMs),
                [task_info]() {
                    return task_info->suspension_acknowledged ||
                           task_info->stop_requested.load(
                               std::memory_order_relaxed);
                });
        }  // task_info->mutex released before logging
        if (!acknowledged) {
            LOG_WARNING(
                "MOCK: Timeout waiting for task '%s' to acknowledge suspension",
                task_name.c_str());
            // Return true anyway, as the suspension flag is set
            return true;
        }
        LOG_DEBUG("MOCK: Task '%s' acknowledged suspension", task_name.c_str());

        return true;
    }

    /**
     * @brief Resumes a suspended task with confirmation
     * @param taskHandle Handle to the task to be resumed
     * @return true if task was successfully resumed, false otherwise
     */
    bool ResumeTask(TaskHandle_t taskHandle) override {
        std::string task_name = "current";
        TaskInfo* task_info = nullptr;

        if (taskHandle) {
            auto* thread = static_cast<std::thread*>(taskHandle);

            bool task_not_found = false;
            {
                std::lock_guard<std::timed_mutex> lock(tasksMutex_);
                auto it = tasks_.find(thread);
                if (it != tasks_.end()) {
                    task_name = it->second.name;
                    task_info = &(it->second);
                    CountTaskHandleUse(it->second, /*is_delete=*/false);
                } else {
                    task_not_found = true;
                }
            }
            if (task_not_found) {
                invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
                LOG_WARNING("MOCK: Task handle %p not found for resume",
                            taskHandle);
                return false;
            }
        } else {
            // vTaskResume(NULL) is an assertion failure on FreeRTOS
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
            task_info = GetThreadLocalTaskInfo();
            if (task_info) {
                task_name = task_info->name;
            }
        }

        if (!task_info) {
            LOG_WARNING(
                "MOCK: The calling thread is not a task, nothing to resume");
            return false;
        }

        {
            std::unique_lock<std::mutex> lock(task_info->mutex);

            // If not suspended, nothing to do
            if (!task_info->suspended) {
                // LOG_DEBUG("MOCK: Task '%s' is already running",
                //   task_name.c_str());
                return true;
            }

            // Set the resumed state and reset acknowledgment flag
            task_info->suspended = false;
            task_info->resume_acknowledged = false;
            task_info->cv.notify_all();
            task_info->notify_cv.notify_all();
        }

        // Notify the task to wake up - notify ALL condition variables
        task_info->cv.notify_all();         // For ShouldStopOrPause
        task_info->notify_cv.notify_all();  // For WaitForNotify - CRITICAL!

        // CRITICAL: Notify all queue condition variables the task is waiting on
        {
            std::lock_guard<std::mutex> lock(task_info->mutex);
            for (auto* queue_cv : task_info->waiting_on_queue_cvs) {
                if (queue_cv) {
                    queue_cv->notify_all();  // For ReceiveFromQueue calls
                }
            }
        }

        // LOG_DEBUG(
        //     "MOCK: Task '%s' resume signal sent to all condition variables",
        //     task_name.c_str());

        // Wait for task to acknowledge the resume. We only wait if this isn't
        // a self-resume, and not for a task blocked in a virtual-time wait:
        // it acknowledges only after that wait ends.
        if (taskHandle && task_info != GetThreadLocalTaskInfo() &&
            !HasIdleWait(task_info)) {
            std::unique_lock<std::mutex> lock(task_info->mutex);
            bool acknowledged = task_info->resume_ack_cv.wait_for(
                lock, std::chrono::milliseconds(kResumeAckTimeoutMs),
                [task_info]() {
                    return task_info->resume_acknowledged ||
                           task_info->stop_requested.load(
                               std::memory_order_relaxed);
                });

            if (!acknowledged) {
                // LOG_DEBUG(
                //     "MOCK: Task '%s' did not acknowledge resume within "
                //     "timeout, "
                //     "but resume signal was sent successfully",
                //     task_name.c_str());
                // Changed from WARNING to DEBUG and improved message
                // Return true anyway as we've sent the resume signal
                return true;
            }

            // LOG_DEBUG("MOCK: Task '%s' acknowledged resume", task_name.c_str());
        }

        return true;
    }

    /**
     * @brief Checks if the current task should pause or stop
     * 
     * This function should be called periodically from task functions that
     * have their own infinite loops. It will block if the task is suspended.
     * 
     * @param taskHandle Handle to the task to check, or nullptr for the current task
     * @return true if the task should stop, false to continue
     */
    bool ShouldStopOrPause() override {
        // Sample stack pointer for the calling task before any other work.
        // Frame address taken in this function — close enough to the user
        // task's deepest frame (RTOS call only adds a few bytes).
        SampleStackUsage(
            GetThreadLocalTaskInfo(),
            reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));

        TaskInfo* task_info = GetThreadLocalTaskInfo();
        if (!task_info) {
            // The calling thread is not a task
            return true;
        }

        // Quick check for stop request without additional locking
        bool should_stop =
            task_info->stop_requested.load(std::memory_order_acquire);
        bool is_suspended = task_info->suspended;

        // If stop requested, return immediately
        if (should_stop) {
            // LOG_DEBUG("MOCK: Task '%s' should stop (quick check)",
            //   task_name.c_str());
            return true;
        }

        if (!is_suspended) {
            AcknowledgeResume(*task_info);
        }

        // If task is suspended, wait until resumed or stop requested
        if (is_suspended) {
            // LOG_DEBUG(
            //     "MOCK: Task '%s' is suspended, waiting for resume or stop",
            //     task_name.c_str());

            std::unique_lock<std::mutex> lock(task_info->mutex);

            // Re-check under task_info->mutex to close the missed-notification
            // window: DeleteTask may have set stop_requested=true after we
            // released tasksMutex_ and before we acquired task_info->mutex.
            if (task_info->stop_requested.load(std::memory_order_acquire)) {
                return true;
            }
            if (!task_info->suspended) {
                // Already resumed between the two locks.
                task_info->resume_acknowledged = true;
                task_info->resume_ack_cv.notify_all();
                return false;
            }

            // Before waiting, acknowledge that we're now suspended
            task_info->suspension_acknowledged = true;
            task_info->suspend_ack_cv.notify_all();

            // Wait with timeout to prevent indefinite blocking
            // Use our waitFor helper that respects virtual time
            bool status = waitFor(
                task_info->cv, lock, 500000 /* 500s timeout */,
                [task_info]() {
                    return !task_info->suspended ||
                           task_info->stop_requested.load(
                               std::memory_order_relaxed);
                },
                WaitKind::kPark);

            if (!status) {
                // LOG_DEBUG("MOCK: Task '%s' wait timeout, rechecking condition",
                //   task_name.c_str());
            } else {
                // LOG_DEBUG("MOCK: Task '%s' condition changed",
                //   task_name.c_str());
            }

            // After wait, recheck stop flag
            if (task_info->stop_requested.load(std::memory_order_relaxed)) {
                // LOG_DEBUG("MOCK: Task '%s' should stop after wait",
                //   task_name.c_str());
                return true;
            }

            // If we're resumed, acknowledge it
            if (!task_info->suspended) {
                task_info->resume_acknowledged = true;
                task_info->resume_ack_cv.notify_all();
                // LOG_DEBUG("MOCK: Task '%s' acknowledged resume",
                //   task_name.c_str());
            }

            // LOG_DEBUG("MOCK: Task '%s' resumed", task_name.c_str());
        }

        return false;
    }

    struct QueueData {
        std::mutex mutex;
        std::condition_variable notEmpty;
        std::condition_variable notFull;
        std::queue<std::vector<uint8_t>> data;
        uint32_t maxSize;
        uint32_t itemSize;
        bool
            isSystemQueue;  // True for system semaphores that bypass virtual time
        std::atomic<uint32_t> size{
            0};  // mirrors data.size(); readable without the queue mutex
    };

    QueueHandle_t CreateQueue(uint32_t length, uint32_t itemSize) override {
        auto* q = new QueueData{
            .mutex = {},     // Default initialize mutex
            .notEmpty = {},  // Default initialize condition variable
            .notFull = {},   // Default initialize condition variable
            .data = {},      // Default initialize queue
            .maxSize = length,
            .itemSize = itemSize,
            .isSystemQueue = false};  // Regular queues respect virtual time
        return q;
    }

    void DeleteQueue(QueueHandle_t queue) override {
        LOG_DEBUG("MOCK: Deleting queue");
        auto* q = static_cast<QueueData*>(queue);
        {
            std::lock_guard<std::mutex> lock(q->mutex);
            int leftover = static_cast<int>(q->data.size());
            if (leftover > 0)
                pending_queue_items_.fetch_sub(leftover,
                                               std::memory_order_relaxed);
        }
        delete q;
    }

    QueueResult SendToQueue(QueueHandle_t queue, const void* item,
                            uint32_t timeout) override {
        auto* q = static_cast<QueueData*>(queue);
        TaskInfo* task_info = GetThreadLocalTaskInfo();
        std::unique_lock<std::mutex> lock(q->mutex);

        if (q->data.size() >= q->maxSize) {
            if (timeout == 0) {
                std::cout << "MOCK: Queue is full, cannot send item"
                          << std::endl;

                return QueueResult::kFull;
            }
            if (task_info != nullptr &&
                task_info->stop_requested.load(std::memory_order_acquire)) {
                return QueueResult::kError;
            }

            // A task blocked on a full queue is busy as soon as room appears.
            if (task_info != nullptr) {
                registerQueueCV(&q->notFull, task_info);
                task_info->waiting_send_queue_.store(q,
                                                     std::memory_order_release);
            }
            bool success = waitFor(
                q->notFull, lock, timeout,
                [q, task_info]() {
                    return q->data.size() < q->maxSize ||
                           (task_info != nullptr &&
                            task_info->stop_requested.load(
                                std::memory_order_acquire));
                },
                WaitKind::kQueue);
            if (task_info != nullptr) {
                task_info->waiting_send_queue_.store(nullptr,
                                                     std::memory_order_release);
                unregisterQueueCV(&q->notFull, task_info);
                if (q->data.size() >= q->maxSize &&
                    task_info->stop_requested.load(std::memory_order_acquire)) {
                    return QueueResult::kError;
                }
            }

            if (!success) {
                std::cout << "MOCK: Queue send timeout" << std::endl;
                return QueueResult::kTimeout;
            }
        }

        auto* bytes = static_cast<const uint8_t*>(item);
        q->data.push(std::vector<uint8_t>(bytes, bytes + q->itemSize));
        q->size.fetch_add(1, std::memory_order_release);
        pending_queue_items_.fetch_add(1, std::memory_order_relaxed);
        q->notEmpty.notify_one();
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

        // Use thread-local cache set in CreateTask — no mutex needed.
        // nullptr for non-task threads (e.g., the test thread).
        TaskInfo* task_info = GetThreadLocalTaskInfo();
        bool is_registered_task = (task_info != nullptr);

        auto* q = static_cast<QueueData*>(queue);
        std::unique_lock<std::mutex> lock(q->mutex);  // M6

        if (q->data.empty()) {
            if (timeout == 0) {
                return QueueResult::kEmpty;
            }

            if (is_registered_task) {
                if (task_info->stop_requested.load(std::memory_order_acquire)) {
                    return QueueResult::kError;
                }

                // Capture suspension state before registering the queue CV.
                // If already suspended, return immediately so the task loop calls
                // ShouldStopOrPause() to acknowledge — avoids virtual-time deadlock.
                bool initial_suspended_state =
                    task_info->suspended.load(std::memory_order_acquire);
                if (initial_suspended_state) {
                    return QueueResult::kTimeout;
                }

                // Register that this task is waiting on this queue's condition variable.
                // Uses task_info overload to avoid acquiring M0 while M6 is held.
                registerQueueCV(&q->notEmpty, task_info);
                task_info->waiting_queue_.store(q, std::memory_order_release);

                bool success = waitFor(
                    q->notEmpty, lock, timeout,
                    [q, task_info, initial_suspended_state]() {
                        if (!q->data.empty()) {
                            return true;
                        }
                        return task_info->stop_requested.load(
                                   std::memory_order_acquire) ||
                               (task_info->suspended.load(
                                    std::memory_order_acquire) !=
                                initial_suspended_state);
                    },
                    WaitKind::kQueue);

                task_info->waiting_queue_.store(nullptr,
                                                std::memory_order_release);
                unregisterQueueCV(&q->notEmpty, task_info);

                if (task_info->stop_requested.load(std::memory_order_acquire)) {
                    return QueueResult::kError;
                }

                if (!success) {
                    return QueueResult::kTimeout;
                }
            } else {
                // Non-task thread (e.g., test thread) - use simple timeout wait
                bool success = waitFor(
                    q->notEmpty, lock, timeout,
                    [q]() { return !q->data.empty(); }, WaitKind::kQueue);

                if (!success) {
                    return QueueResult::kTimeout;
                }
            }
        }

        if (is_registered_task &&
            task_info->stop_requested.load(std::memory_order_acquire)) {
            return QueueResult::kError;
        }

        if (q->data.empty()) {
            return QueueResult::kEmpty;
        }

        auto& item = q->data.front();
        memcpy(buffer, item.data(), q->itemSize);
        q->data.pop();
        q->size.fetch_sub(1, std::memory_order_release);
        pending_queue_items_.fetch_sub(1, std::memory_order_relaxed);
        q->notFull.notify_one();
        return QueueResult::kOk;
    }

    uint32_t getQueueMessagesWaiting(QueueHandle_t queue) override {
        auto* q = static_cast<QueueData*>(queue);
        std::lock_guard<std::mutex> lock(q->mutex);
        return static_cast<uint32_t>(q->data.size());
    }

    /**
     * @brief Delays the current task for the specified time
     * 
     * In real-time mode, this uses actual thread sleep
     * In virtual time mode, this registers a wait that can be unblocked by advanceTime
     * 
     * @param ms Number of milliseconds to delay
     */
    /**
     * @brief Ends a delay that a stop or an interrupt request cut short
     *
     * With exceptions enabled it throws TaskTerminationException, which
     * unwinds the task function. Without them it returns, delay() returns at
     * once and the task function ends on its own next ShouldStopOrPause()
     * test.
     */
    static void EndInterruptedDelay() {
#if LORAMESHER_HAS_EXCEPTIONS
        throw TaskTerminationException();
#endif
    }

    void delay(uint32_t ms) override {
        // Find the current task's TaskInfo (needed for both real-time and virtual time modes)
        TaskInfo* task_info = GetThreadLocalTaskInfo();

        if (!task_info) {
            LOG_WARNING(
                "MOCK: Could not find TaskInfo for current thread in delay()");
            // Fallback to non-interruptible sleep
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            return;
        }

        // Check if stop or delay interruption was already requested
        {
            std::lock_guard<std::mutex> lock(task_info->mutex);
            if (task_info->stop_requested.load(std::memory_order_relaxed) ||
                task_info->delay_interrupted.load(std::memory_order_acquire)) {
                EndInterruptedDelay();
                return;
            }
        }

        if (timeMode_ == TimeMode::kRealTime) {
            // Real-time mode: Use interruptible wait with condition variable
            std::unique_lock<std::mutex> lock(task_info->mutex);
            task_info->delay_cv.wait_for(
                lock, std::chrono::milliseconds(ms), [task_info]() {
                    return task_info->stop_requested.load(
                               std::memory_order_relaxed) ||
                           task_info->delay_interrupted.load(
                               std::memory_order_acquire);
                });

            // After wait returns, check if we were interrupted
            if (task_info->stop_requested.load(std::memory_order_relaxed) ||
                task_info->delay_interrupted.load(std::memory_order_acquire)) {
                EndInterruptedDelay();
                return;
            }
            return;
        }

        // Virtual time mode continues below
        if (ms == 0) {
            return;
        }

        // Register this task as waiting until the wake time
        const uint64_t wakeTimeMs =
            virtualTimeMsAtomic_.load(std::memory_order_acquire) + ms;
        bool fired = false;
        uint64_t wait_id =
            registerWait(&task_info->delay_cv, &task_info->mutex, wakeTimeMs,
                         WaitKind::kDelay, task_info, &fired);

        // Wait until advanceTime fires this wait, or stop or delay
        // interruption is requested
        {
            std::unique_lock<std::mutex> lock(task_info->mutex);
            task_info->delay_cv.wait(lock, [&fired, task_info]() {
                return fired ||
                       task_info->stop_requested.load(
                           std::memory_order_relaxed) ||
                       task_info->delay_interrupted.load(
                           std::memory_order_acquire);
            });

            // After wait returns, check if we were woken due to termination request
            if (task_info->stop_requested.load(std::memory_order_relaxed) ||
                task_info->delay_interrupted.load(std::memory_order_acquire)) {
                // Release M1 before acquiring M2 (timeMutex_) to maintain lock order.
                lock.unlock();
                unregisterWait(wait_id);
                EndInterruptedDelay();
                return;
            }
        }

        // Clean up (in case we were woken by something other than advanceTime)
        unregisterWait(wait_id);
    }

    /**
     * @brief Sleep @p ms as counted by the node's sleep clock
     *
     * With a sleep-clock error (SetSleepClockError()) less or more real time
     * passes. The node's clock stands still during the sleep, as no task runs
     * on a sleeping MCU, and then jumps forward by the count, as ESP32
     * esp_timer does after a light sleep. A wake-up set with
     * SetLightSleepWakeAfter() ends the sleep before @p ms.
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
     * @param node_address Node address as passed to
     *        SetCurrentTaskNodeAddress() (e.g. "0x1001")
     * @param ppm Error in parts per million (positive: the clock runs fast)
     */
    void SetSleepClockError(const std::string& node_address, int32_t ppm) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        sleep_clock_errors_ppm_[node_address] = ppm;
    }

    /**
     * @brief Wake a node from every light sleep after a given real time
     *
     * Models a wake-up source other than the sleep timer, such as a GPIO.
     * Light sleeps shorter than @p real_ms end on their timer.
     *
     * @param node_address Node address as passed to
     *        SetCurrentTaskNodeAddress() (e.g. "0x1001")
     * @param real_ms Longest real time a light sleep lasts, 0 for no limit
     */
    void SetLightSleepWakeAfter(const std::string& node_address,
                                uint32_t real_ms) {
        std::lock_guard<std::mutex> lock(node_clock_mutex_);
        light_sleep_wake_after_ms_[node_address] = real_ms;
    }

    /**
     * @brief A node's request to deep-sleep, recorded by DeepSleep()
     */
    struct DeepSleepRequest {
        std::string node_address;  ///< Node that asked to sleep
        uint64_t wake_at_ms;       ///< Virtual time at which it wakes up
    };

    /**
     * @brief Record a deep-sleep request and park the calling task
     *
     * The task never returns, like a real deep sleep: it stays parked until
     * the test powers the node off (deleting the task ends the park).
     * In a build without exceptions the call returns at that moment.
     * TakeDeepSleepRequests() hands the request to the test.
     */
    void DeepSleep(uint32_t ms) override {
        {
            std::lock_guard<std::mutex> lock(node_clock_mutex_);
            deep_sleep_requests_.push_back(
                {GetCurrentTaskNodeAddress(), getVirtualTime() + ms});
        }
#if LORAMESHER_HAS_EXCEPTIONS
        while (true) {
            delay(kDeepSleepParkMs);
        }
#else
        // Without exceptions the park ends when the task is stopped or
        // powered off, and the call returns like a deep sleep that the
        // platform does not support.
        while (!IsCurrentTaskAskedToStop()) {
            delay(kDeepSleepParkMs);
        }
#endif
    }

    /**
     * @brief Whether the calling task was deleted or powered off
     *
     * @return false for a thread that is not a task
     */
    bool IsCurrentTaskAskedToStop() {
        TaskInfo* task_info = GetThreadLocalTaskInfo();
        return task_info != nullptr &&
               (task_info->stop_requested.load(std::memory_order_acquire) ||
                task_info->delay_interrupted.load(std::memory_order_acquire));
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
     * @param node_address Node address as passed to
     *        SetCurrentTaskNodeAddress() (e.g. "0x1001")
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
     * @brief Gets the current tick count (time)
     * 
     * In real-time mode, returns actual system time
     * In virtual time mode, returns the virtual time counter, plus the
     * calling node's offset after ContinueTickCountFrom(); it stands still
     * while the node light-sleeps
     * 
     * @return Current time in milliseconds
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
    uint32_t BaseTickCount() {
        if (timeMode_ == TimeMode::kRealTime) {
            // In real-time mode, use actual system time
            auto now = std::chrono::steady_clock::now();
            auto duration = now.time_since_epoch();
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       duration)
                .count();
        } else {
            // In virtual time mode, return the virtual time
            return static_cast<uint32_t>(
                virtualTimeMsAtomic_.load(std::memory_order_acquire));
        }
    }

    void StartScheduler() override {
        // Nothing to do in mock implementation
    }

    /**
     * @brief Gets the stack watermark for a task
     * @param taskHandle Handle to the task, or nullptr for the current task
     * @return Current stack watermark value in bytes
     */
    uint32_t getTaskStackWatermark(TaskHandle_t taskHandle) override {
        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        if (taskHandle == nullptr) {
            const TaskInfo* info = GetThreadLocalTaskInfo();
            return info ? ComputeFreeStackBytes(*info) : 0;
        }

        auto* thread = static_cast<std::thread*>(taskHandle);
        if (auto it = tasks_.find(thread); it != tasks_.end()) {
            return ComputeFreeStackBytes(it->second);
        }

        return 0;
    }

    /**
     * @brief Gets the current state of a task
     * @param taskHandle Handle to the task, or nullptr for the current task
     * @return Task state
     */
    TaskState getTaskState(TaskHandle_t taskHandle) override {
        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        if (taskHandle == nullptr) {
            if (const TaskInfo* info = GetThreadLocalTaskInfo()) {
                return info->suspended ? TaskState::kSuspended
                                       : TaskState::kRunning;
            }
        } else {
            auto* thread = static_cast<std::thread*>(taskHandle);
            if (auto it = tasks_.find(thread); it != tasks_.end()) {
                return it->second.suspended ? TaskState::kSuspended
                                            : TaskState::kRunning;
            }
        }

        return TaskState::kUnknown;
    }

    std::vector<TaskStats> getSystemTaskStats() override {
        std::vector<TaskStats> stats;
        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        for (const auto& [thread, info] : tasks_) {
            stats.push_back(
                TaskStats{.name = info.name,
                          .state = info.suspended ? TaskState::kSuspended
                                                  : TaskState::kRunning,
                          .stackWatermark = ComputeFreeStackBytes(info),
                          .runtime = 0});
        }

        return stats;
    }

    // The rest of the methods remain the same...
    void* RegisterISR(void (*callback)(), uint8_t pin = 0,
                      int mode = 0) override {
        // Prevent unused parameter warnings
        (void)pin;
        (void)mode;

        // Store the callback for testing purposes
        std::lock_guard<std::mutex> lock(isrMutex_);
        registeredISRs_.push_back(callback);
        return reinterpret_cast<void*>(callback);
    }

    // Helper method for testing
    void triggerISR(void* handle) {
        auto callback = reinterpret_cast<void (*)()>(handle);
        if (callback) {
            callback();
        }
    }

    /**
     * @brief Notifies a task, waking it if it was waiting for notification
     * @param task_handle Handle to the task to notify, or nullptr for the current task
     */
    void NotifyTaskFromISR(TaskHandle_t task_handle) override {
        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        if (task_handle == nullptr) {
            if (TaskInfo* info = GetThreadLocalTaskInfo()) {
                SetNotificationPending(*info);
            }
        } else {
            auto* thread = static_cast<std::thread*>(task_handle);

            if (auto it = tasks_.find(thread); it != tasks_.end()) {
                SetNotificationPending(it->second);
            }
        }
    }

    QueueResult NotifyTask(TaskHandle_t task_handle, uint32_t value) override {
        // Prevent unused parameter warnings
        (void)value;

        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        if (task_handle == nullptr) {
            if (TaskInfo* info = GetThreadLocalTaskInfo()) {
                SetNotificationPending(*info);
                return QueueResult::kOk;
            }
        } else {
            auto* thread = static_cast<std::thread*>(task_handle);

            if (auto it = tasks_.find(thread); it != tasks_.end()) {
                SetNotificationPending(it->second);
                return QueueResult::kOk;
            }
        }

        return QueueResult::kError;
    }

    QueueResult WaitForNotify(uint32_t timeout) override {
        // LOG_DEBUG("MOCK: Waiting for notification with timeout %u ms", timeout);

        // Only a task can wait for a notification
        TaskInfo* task_info = GetThreadLocalTaskInfo();
        if (!task_info) {
            return QueueResult::kError;
        }

        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);

            // Quick check for stop request or pending notification without waiting
            if (task_info->stop_requested.load(std::memory_order_relaxed)) {
                // std::cout << "MOCK: Task received stop request during WaitForNotify" << std::endl;
                return QueueResult::kError;
            }

            // IMPORTANT: Check for suspension before checking notification
            if (task_info->suspended) {
                // std::cout << "MOCK: Task is suspended during WaitForNotify, will wait for resume" << std::endl;
                // Don't return error here - we should wait for resume or stop
            }

            if (!task_info->suspended.load(std::memory_order_acquire)) {
                AcknowledgeResume(*task_info);
            }

            // If we already have a pending notification and not suspended, consume it
            if (task_info->notification_pending.load(
                    std::memory_order_acquire) &&
                !task_info->suspended.load(std::memory_order_acquire)) {
                task_info->notification_pending.store(
                    false, std::memory_order_relaxed);
                // std::cout << "MOCK: Consumed pending notification immediately" << std::endl;
                return QueueResult::kOk;
            }
        }

        // If timeout is 0, don't wait
        if (timeout == 0) {
            return QueueResult::kTimeout;
        }

        // Wait for notification, resume, or stop request
        {
            std::unique_lock<std::mutex> lock(task_info->mutex);

            // Remember the initial suspension state to detect changes
            bool initial_suspended_state =
                task_info->suspended.load(std::memory_order_acquire);

            // If already suspended on entry, acknowledge now. SuspendTask may have
            // fired notify_cv before cv.wait_until is registered, so the notification
            // is lost; without this, SuspendTask waits indefinitely for
            // suspension_acknowledged that never gets set.
            if (initial_suspended_state) {
                task_info->suspension_acknowledged.store(
                    true, std::memory_order_release);
                task_info->suspend_ack_cv.notify_all();
            }

            // Capture task_info pointer to avoid acquiring tasksMutex_ (M0) inside
            // the predicate while task_info->mutex (M1) is held by waitFor's
            // cv.wait_until, which would create a M1 → M0 lock-order inversion.
            // task_info is stable: this thread cannot be deleted while executing here.
            auto wait_predicate = [task_info, initial_suspended_state]() {
                if (task_info->stop_requested.load(std::memory_order_acquire))
                    return true;
                bool currently_suspended =
                    task_info->suspended.load(std::memory_order_acquire);
                // If we were just resumed, acknowledge it using CAS to avoid races.
                if (initial_suspended_state && !currently_suspended) {
                    bool expected = false;
                    if (task_info->resume_acknowledged.compare_exchange_strong(
                            expected, true, std::memory_order_acq_rel)) {
                        task_info->resume_ack_cv.notify_all();
                    }
                }
                // Return true if:
                // 1. Not suspended AND have pending notification (normal notification)
                // 2. Suspension state changed (got suspended or resumed)
                return (!currently_suspended &&
                        task_info->notification_pending.load(
                            std::memory_order_acquire)) ||
                       (currently_suspended != initial_suspended_state);
            };

            if (timeout == MAX_DELAY) {
                // Use our waitFor helper with a very long timeout
                waitFor(task_info->notify_cv, lock,
                        3600 * 1000,  // 1 hour timeout as MAX_DELAY equivalent
                        wait_predicate, WaitKind::kNotify);
            } else {
                // Regular timeout case
                waitFor(task_info->notify_cv, lock, timeout, wait_predicate,
                        WaitKind::kNotify);
            }
        }

        // After waiting, check what happened
        {
            std::lock_guard<std::timed_mutex> lock(tasksMutex_);

            if (task_info->stop_requested.load(std::memory_order_relaxed)) {
                // std::cout << "MOCK: Task received stop request after wait in WaitForNotify" << std::endl;
                return QueueResult::kError;
            }

            // Check what caused us to wake up
            if (task_info->suspended) {
                // std::cout << "MOCK: WaitForNotify woke up due to suspension" << std::endl;

                // IMPORTANT: Acknowledge the suspension here since we detected it
                // This prevents SuspendTask from waiting indefinitely
                if (!task_info->suspension_acknowledged) {
                    task_info->suspension_acknowledged = true;
                    task_info->suspend_ack_cv.notify_all();
                    // std::cout << "MOCK: WaitForNotify acknowledged suspension" << std::endl;
                }

                // Don't consume any pending notification while suspended
                return QueueResult::
                    kTimeout;  // Return timeout to indicate we should check suspension state
            }

            if (task_info->notification_pending.load(
                    std::memory_order_acquire)) {
                // Notification received and we're not suspended, consume it
                task_info->notification_pending.store(
                    false, std::memory_order_relaxed);
                // std::cout << "MOCK: Notification received after wait" << std::endl;
                return QueueResult::kOk;
            } else {
                // Timeout occurred
                // std::cout << "MOCK: Notification wait timeout" << std::endl;
                return QueueResult::kTimeout;
            }
        }
    }

    /**
     * @brief Creates a binary semaphore using a queue
     * 
     * A binary semaphore is implemented as a queue of length 1, with item size 0.
     * When the queue is empty, the semaphore is unavailable.
     * When the queue has an item, the semaphore is available.
     * 
     * @return Handle to the created semaphore
     */
    SemaphoreHandle_t CreateBinarySemaphore() override {

        std::cout << "MOCK: Creating binary semaphore" << std::endl;

        // Create a queue with length 1 and item size 0 (we don't need to store data)
        QueueHandle_t queue = CreateQueue(1, sizeof(uint8_t));

        // Binary semaphores in FreeRTOS start in the "unavailable" (taken) state
        // The queue starts empty, which correctly represents this state
        // No initialization needed - matches xSemaphoreCreateBinary() behavior

        return queue;
    }

    /**
     * @brief Creates a counting semaphore using a queue
     * 
     * A counting semaphore is implemented as a queue with length equal to maxCount.
     * The queue contains dummy items representing available tokens.
     * 
     * @param maxCount Maximum count value
     * @param initialCount Initial count value
     * @return Handle to the created semaphore
     */
    SemaphoreHandle_t CreateCountingSemaphore(uint32_t maxCount,
                                              uint32_t initialCount) override {
        // Validate parameters
        if (initialCount > maxCount) {
            initialCount = maxCount;
        }

        // Create a queue with length maxCount and item size 1 (we just need a token)
        QueueHandle_t queue = CreateQueue(maxCount, sizeof(uint8_t));

        // Add initialCount items to the queue
        uint8_t dummy =
            1;  // Dummy data, we only care about the presence of an item
        for (uint32_t i = 0; i < initialCount; i++) {
            SendToQueue(queue, &dummy, 0);
        }

        return queue;
    }

    /**
     * @brief Deletes a semaphore
     * @param semaphore Handle to the semaphore to delete
     */
    void DeleteSemaphore(SemaphoreHandle_t semaphore) override {
        DeleteQueue(semaphore);
    }

    /**
     * @brief Takes (acquires) a semaphore
     *
     * Taking a semaphore is equivalent to receiving an item from the queue.
     * If the queue is empty (semaphore unavailable), this will block until
     * an item becomes available or the timeout expires.
     *
     * @param semaphore Handle to the semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    bool TakeSemaphore(SemaphoreHandle_t semaphore, uint32_t timeout) override {
        uint8_t dummy;
        QueueResult result = ReceiveFromQueue(semaphore, &dummy, timeout);
        return result == QueueResult::kOk;
    }

    /**
     * @brief Gives (releases) a semaphore
     *
     * Giving a semaphore is equivalent to sending an item to the queue.
     * This makes the semaphore available for another thread to take.
     *
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSemaphore(SemaphoreHandle_t semaphore) override {
        uint8_t dummy = 1;  // Dummy data
        QueueResult result = SendToQueue(semaphore, &dummy, 0);
        return result == QueueResult::kOk;
    }

    /**
     * @brief Gives (releases) a semaphore from an ISR context
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSemaphoreFromISR(SemaphoreHandle_t semaphore) override {
        uint8_t dummy = 1;  // Dummy data
        QueueResult result = SendToQueue(semaphore, &dummy, 0);
        return result == QueueResult::kOk;
    }

    /**
     * @brief Creates a system-level mutex using wall-clock time.
     *
     * System semaphores explicitly bypass virtual-time mode and always operate
     * on real (wall-clock) time. This is required for infrastructure components
     * such as logging and diagnostics, which must remain functional regardless
     * of test-time control or time virtualization.
     *
     * The returned semaphore has process lifetime and is intentionally never
     * destroyed. Destroying a std::timed_mutex during static shutdown or while
     * it may still be locked results in undefined behavior. The operating system
     * will reclaim the resources when the process exits.
     *
     * LeakSanitizer is explicitly instructed to ignore this allocation to avoid
     * reporting a false-positive leak for this intentional process-lifetime object.
     *
     * @return Handle to the created system semaphore
     */
    SemaphoreHandle_t CreateSystemSemaphore() override {
        std::timed_mutex* system_mutex = new std::timed_mutex();
        __lsan_ignore_object(system_mutex);
        return (SemaphoreHandle_t)system_mutex;
    }

    /**
     * @brief Takes a system semaphore (always uses real-time)
     *
     * This method bypasses virtual time mode and always uses wall-clock timing.
     * It's specifically for system semaphores created with CreateSystemSemaphore().
     *
     * @param semaphore Handle to the system semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    bool TakeSystemSemaphore(SemaphoreHandle_t semaphore,
                             uint32_t timeout) override {
        if (!semaphore) {
            return false;
        }

        auto* mutex = static_cast<std::timed_mutex*>(semaphore);

        if (timeout == 0) {
            // No wait - try immediate lock
            return mutex->try_lock();
        } else if (timeout == MAX_DELAY) {
            // Wait forever
            mutex->lock();
            return true;
        } else {
            // Timed wait
            return mutex->try_lock_for(std::chrono::milliseconds(timeout));
        }
    }

    /**
     * @brief Gives a system semaphore
     *
     * @param semaphore Handle to the system semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSystemSemaphore(SemaphoreHandle_t semaphore) override {
        if (!semaphore) {
            return false;
        }

        auto* mutex = static_cast<std::timed_mutex*>(semaphore);
        mutex->unlock();
        return true;
    }

    /**
     * @brief Deletes a system semaphore
     * @param semaphore Handle to the system semaphore to delete
     */
    void DeleteSystemSemaphore(SemaphoreHandle_t semaphore) override {
        if (!semaphore) {
            return;
        }

        auto* mutex = static_cast<std::timed_mutex*>(semaphore);

        // Safety check: Only delete if mutex is unlocked
        // This prevents SIGABRT from deleting a locked mutex
        if (mutex->try_lock()) {
            // Mutex was unlocked, safe to delete
            mutex->unlock();
            delete mutex;
        } else {
            // Mutex is locked - skip deletion to avoid crash
            // This is acceptable during program shutdown
            std::cout << "MOCK: System semaphore is locked, skipping deletion "
                         "to prevent SIGABRT"
                      << std::endl;
        }
    }

    /**
     * @brief Cross-platform thread/task yield function
     *
     * Allows a task to yield execution to other tasks of equal priority.
     */
    inline void YieldTask() override { std::this_thread::yield(); }

    /**
     * @brief Registers a timer callback that will be called when time advances
     * 
     * This method is only relevant in virtual time mode.
     * 
     * @param callback Function to call when timer expires
     * @param delayMs Delay before first trigger in milliseconds
     * @param periodMs Repeat period (0 for one-shot timer)
     * @return Timer ID for later management
     */
    uint32_t createTimer(std::function<void()> callback, uint32_t delayMs,
                         uint32_t periodMs = 0) {
        uint32_t timerId;
        uint64_t expiryTime;
        {
            std::lock_guard<std::mutex> lock(timeMutex_);

            TimerCallback timer;
            timer.callback = callback;
            timer.expiryTime = virtualTimeMs_ + delayMs;
            timer.period = periodMs;
            timer.active = true;

            timerId = static_cast<uint32_t>(timerCallbacks_.size());
            expiryTime = timer.expiryTime;
            timerCallbacks_.push_back(timer);
        }  // timeMutex_ released

        LOG_DEBUG("MOCK: Created timer %u, expires at %llu ms, period %u ms",
                  timerId, (unsigned long long)expiryTime, periodMs);

        return timerId;
    }

    /**
     * @brief Stops a previously created timer
     * 
     * @param timerId ID of the timer to stop
     * @return true if timer was found and stopped, false otherwise
     */
    bool stopTimer(uint32_t timerId) {
        bool invalid = false;
        {
            std::lock_guard<std::mutex> lock(timeMutex_);

            if (timerId >= timerCallbacks_.size()) {
                invalid = true;
            } else {
                timerCallbacks_[timerId].active = false;
            }
        }  // timeMutex_ released

        if (invalid) {
            LOG_WARNING("MOCK: Invalid timer ID %u", timerId);
            return false;
        }
        LOG_DEBUG("MOCK: Stopped timer %u", timerId);
        return true;
    }

    /**
     * @brief Kind of a registered virtual-time wait
     *
     * Delay, notification and queue waits mean the task is idle until an
     * event arrives. A park wait is idle only while the task is suspended.
     * Other waits (acknowledgement handshakes) are transient: the task is
     * still considered running.
     */
    enum class WaitKind : uint8_t { kDelay, kNotify, kQueue, kPark, kOther };

    /**
     * @brief Wait on a condition variable, honouring virtual time
     *
     * @param cv The condition variable to wait on
     * @param lock The unique lock protecting the condition variable
     * @param relTimeMs The relative time to wait in milliseconds
     * @param pred The predicate function that determines when to stop waiting
     * @param kind Kind of wait, used to decide whether the task is idle
     * @return true if predicate became true, false if timeout occurred
     */
    template <typename Predicate>
    bool waitFor(std::condition_variable& cv,
                 std::unique_lock<std::mutex>& lock, uint32_t relTimeMs,
                 Predicate pred, WaitKind kind = WaitKind::kOther) {
        if (timeMode_ == TimeMode::kRealTime) {
            // In real-time mode, use standard wait_for
            return cv.wait_for(lock, std::chrono::milliseconds(relTimeMs),
                               pred);
        }

        // Fast path: check predicate before waiting
        if (pred()) {
            return true;
        }
        if (relTimeMs == 0) {
            return false;
        }

        // Register the wait with its virtual deadline. The virtual clock does
        // not move while this thread runs, so reading the atomic mirror here
        // yields the current instant.
        const uint64_t wakeTimeMs =
            virtualTimeMsAtomic_.load(std::memory_order_acquire) + relTimeMs;
        bool fired = false;
        lock.unlock();
        uint64_t wait_id = registerWait(&cv, lock.mutex(), wakeTimeMs, kind,
                                        GetThreadLocalTaskInfo(), &fired);
        lock.lock();

        // The deadline counts as reached only when advanceTime() fires this
        // wait, which it does under the caller's mutex, so waits due at the
        // same instant run one at a time. The short real-time timeout only
        // bounds the latency of notifications sent without that mutex.
        auto combined_pred = [&fired, &pred]() {
            return fired || pred();
        };
        while (!cv.wait_for(lock, std::chrono::milliseconds(kWaitPollMs),
                            combined_pred)) {
            if (timeMode_ != TimeMode::kVirtualTime) {
                break;
            }
        }

        // Unlock the caller's lock before acquiring timeMutex_ to keep the
        // timeMutex_ -> caller-mutex lock order.
        lock.unlock();
        unregisterWait(wait_id);
        lock.lock();

        // Return true only if the predicate is satisfied
        return pred();
    }

    /**
     * @brief Draw a random value from the caller's random stream
     *
     * Every node owns an independent stream, selected by the node address of
     * the calling task and seeded from the SeedRandom() seed and that address.
     * A node's sequence therefore does not depend on how its draws interleave
     * with other nodes' draws. Non-task threads (e.g. the test thread) share
     * one separate stream; a task without a node address uses a stream keyed
     * by its task name.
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
     * Restarts all streams: the next draw of each node starts its sequence
     * for @p seed.
     *
     * @param seed The seed value
     */
    void SeedRandom(uint32_t seed) {
        std::lock_guard<std::mutex> lock(prng_mutex_);
        prng_seed_ = seed;
        prng_streams_.clear();
    }

    /**
     * @brief Set the node address for the current task
     * @param address The node address (e.g., "0x1001"), max 7 chars
     */
    void SetCurrentTaskNodeAddress(const char* address) override {
        // Update thread-local cache first for immediate availability
        setThreadLocalNodeAddress(address);

        std::lock_guard<std::timed_mutex> lock(tasksMutex_);

        // Update the TaskInfo of the calling task, if it is one
        if (TaskInfo* task_info = GetThreadLocalTaskInfo()) {
            snprintf(task_info->node_address, sizeof(task_info->node_address),
                     "%s", address);
        }
    }

    /**
     * @brief Get the node address for the current task
     * @return The node address, or "" if not set
     */
    const char* GetCurrentTaskNodeAddress() const override {
        // First try thread-local cache for best performance
        const char* cached = getThreadLocalNodeAddress();
        if (cached[0] != '\0') {
            return cached;
        }

        // Fall back to the address stored for the calling task. Only the
        // task itself writes it, so it can read it without a lock.
        if (const TaskInfo* task_info = GetThreadLocalTaskInfo()) {
            if (task_info->node_address[0] != '\0') {
                setThreadLocalNodeAddress(task_info->node_address);
            }
            return task_info->node_address;
        }
        return "";
    }

   private:
    /**
     * @brief Thread-local storage for node address cache
     * This avoids mutex contention in GetCurrentTaskNodeAddress()
     */
    static thread_local char thread_local_node_address_[8];

    /**
     * @brief Sample the current stack pointer against the calling task's
     * recorded base, update peak_stack_used, and abort if the peak has
     * reached or exceeded the configured stack size.
     *
     * Called from hot RTOS paths (ShouldStopOrPause, etc.). Cheap when no
     * task is registered or budget hasn't been exceeded; aborts the test
     * loudly when the caller's stack usage crosses the configured budget,
     * surfacing on native what would be a hard FreeRTOS overflow on ESP32.
     */
    /**
     * @brief Compute free stack bytes from peak observed usage. Returns 0 when
     * no sample has been taken yet (task hasn't called into the RTOS) or when
     * usage has met/exceeded the configured budget.
     */
    static inline uint32_t ComputeFreeStackBytes(const TaskInfo& info) {
        if (info.stack_size == 0) {
            return 0;
        }
        uint32_t used = info.peak_stack_used.load(std::memory_order_relaxed);
        if (used == 0) {
            return info.stack_size;
        }
        return used >= info.stack_size ? 0u : info.stack_size - used;
    }

    static inline void SampleStackUsage(TaskInfo* info,
                                        uintptr_t current_frame) {
        if (!info) {
            return;
        }
        uintptr_t base = info->stack_base_addr.load(std::memory_order_relaxed);
        if (base == 0 || current_frame >= base) {
            return;
        }
        uint32_t used = static_cast<uint32_t>(base - current_frame);
        uint32_t prev = info->peak_stack_used.load(std::memory_order_relaxed);
        while (used > prev && !info->peak_stack_used.compare_exchange_weak(
                                  prev, used, std::memory_order_relaxed)) {}
        if (info->stack_size > 0 && used >= info->stack_size) {
            std::fprintf(stderr,
                         "\n*** MOCK STACK OVERFLOW: task '%s' used %u "
                         "bytes, budget=%u ***\n",
                         info->name.c_str(), used, info->stack_size);
            std::abort();
        }
    }

    /**
     * @brief Key of the random stream used by the calling thread
     */
    static std::string RandomStreamKey() {
        // A thread acting for a node (a task, or the test thread while it
        // sets up that node) draws from the node's stream
        const char* address = getThreadLocalNodeAddress();
        if (address[0] != '\0') {
            return std::string("node:") + address;
        }
        const TaskInfo* info = GetThreadLocalTaskInfo();
        if (info == nullptr) {
            return "<host>";
        }
        return "task:" + info->name;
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

    /**
     * @brief Returns a reference to this thread's own TaskInfo pointer.
     * Set once in CreateTask before the task function runs, cleared on exit.
     * Nullptr for non-task threads (e.g., test thread).
     * This pointer is the identity of a task: the entry stays allocated
     * until the thread has exited, and no lookup by thread id is involved,
     * because the system gives the id of a finished thread to a new one.
     */
    static TaskInfo*& GetThreadLocalTaskInfo() {
        thread_local TaskInfo* info = nullptr;
        return info;
    }

    /**
     * @brief Set the thread-local node address cache
     * @param address The node address to cache
     */
    static void setThreadLocalNodeAddress(const char* address) {
        snprintf(thread_local_node_address_, sizeof(thread_local_node_address_),
                 "%s", address);
    }

    /**
     * @brief Get the thread-local node address cache
     * @return The cached node address, or "" if not cached
     */
    static const char* getThreadLocalNodeAddress() {
        return thread_local_node_address_;
    }

    /**
     * @brief Register a queue condition variable that the current task is waiting on
     * @param cv Pointer to the condition variable
     * @return true if successfully registered, false otherwise
     */
    bool registerQueueCV(std::condition_variable* cv) {
        if (!cv)
            return false;

        TaskInfo* task_info = GetThreadLocalTaskInfo();
        if (!task_info)
            return false;

        {
            std::lock_guard<std::mutex> task_lock(task_info->mutex);
            task_info->waiting_on_queue_cvs.push_back(cv);
            task_info->queue_cv_count_.fetch_add(1, std::memory_order_relaxed);
        }  // task_info->mutex released

        tasks_blocked_cv_.notify_all();
        return true;
    }

    /**
     * @brief Unregister a queue condition variable that the current task was waiting on
     * @param cv Pointer to the condition variable
     * @return true if successfully unregistered, false otherwise
     */
    bool unregisterQueueCV(std::condition_variable* cv) {
        if (!cv)
            return false;

        TaskInfo* task_info = GetThreadLocalTaskInfo();
        if (!task_info)
            return false;

        bool found = false;
        {
            std::lock_guard<std::mutex> task_lock(task_info->mutex);
            auto& cvs = task_info->waiting_on_queue_cvs;
            auto it = std::find(cvs.begin(), cvs.end(), cv);
            if (it != cvs.end()) {
                cvs.erase(it);
                task_info->queue_cv_count_.fetch_sub(1,
                                                     std::memory_order_relaxed);
                found = true;
            }
        }
        if (found)
            tasks_blocked_cv_.notify_all();
        return found;
    }

    /**
     * @brief Register a queue CV with a pre-fetched task_info — avoids M0 acquisition.
     * Call this overload when task_info is already known and q->mutex (M6) is held,
     * to prevent a M6→M0 lock-order inversion.
     */
    bool registerQueueCV(std::condition_variable* cv, TaskInfo* task_info) {
        if (!cv || !task_info)
            return false;
        {
            std::lock_guard<std::mutex> task_lock(
                task_info->mutex);  // M1 only, no M0
            task_info->waiting_on_queue_cvs.push_back(cv);
            task_info->queue_cv_count_.fetch_add(1, std::memory_order_relaxed);
        }
        tasks_blocked_cv_.notify_all();
        return true;
    }

    /**
     * @brief Unregister a queue CV with a pre-fetched task_info — avoids M0 acquisition.
     */
    bool unregisterQueueCV(std::condition_variable* cv, TaskInfo* task_info) {
        if (!cv || !task_info)
            return false;
        bool found = false;
        {
            std::lock_guard<std::mutex> task_lock(
                task_info->mutex);  // M1 only, no M0
            auto& cvs = task_info->waiting_on_queue_cvs;
            auto it = std::find(cvs.begin(), cvs.end(), cv);
            if (it != cvs.end()) {
                cvs.erase(it);
                task_info->queue_cv_count_.fetch_sub(1,
                                                     std::memory_order_relaxed);
                found = true;
            }
        }
        if (found)
            tasks_blocked_cv_.notify_all();
        return found;
    }

    /**
     * @brief Check if the current task has been marked for deletion
     * @return true if task should stop, false otherwise
     */
    bool isCurrentTaskDeleted() {
        TaskInfo* task_info = GetThreadLocalTaskInfo();
        if (!task_info) {
            // The calling thread is not a task
            return true;
        }

        // Use atomic load with acquire ordering to ensure we see the latest value
        return task_info->stop_requested.load(std::memory_order_acquire);
    }

    /**
     * @brief Request a task stop and wake it from whatever it waits on
     */
    void WakeTaskToStop(TaskInfo& task_info) {
        // Update stop_requested and suspended under task_info.mutex so that
        // ShouldStopOrPause's re-check (also under task_info.mutex) sees the
        // updated state before notify_all(). This closes the
        // missed-notification race where notify fires before the waiter
        // enters cv.wait_for.
        {
            std::lock_guard<std::mutex> lock(task_info.mutex);
            task_info.stop_requested.store(true, std::memory_order_release);
            task_info.suspended.store(false, std::memory_order_release);

            // Notify all queue condition variables the task is waiting on
            for (auto* queue_cv : task_info.waiting_on_queue_cvs) {
                if (queue_cv) {
                    queue_cv->notify_all();  // For ReceiveFromQueue calls
                }
            }
        }

        // Notify all condition variables the task might be waiting on
        task_info.cv.notify_all();              // For ShouldStopOrPause
        task_info.notify_cv.notify_all();       // For WaitForNotify
        task_info.suspend_ack_cv.notify_all();  // For suspend acknowledgment
        task_info.resume_ack_cv.notify_all();   // For resume acknowledgment
        task_info.delay_cv.notify_all();        // For delay() calls
        tasks_blocked_cv_.notify_all();
    }

    /**
     * @brief Count a misuse of an existing task's handle: any call on a task
     * whose function returned, and a delete from another thread of a task
     * that is still running. Tasks stopped by PowerOffNodeTasks() are exempt.
     */
    void CountTaskHandleUse(const TaskInfo& info, bool is_delete) {
        if (info.powered_off.load(std::memory_order_acquire)) {
            return;
        }
        if (info.exited.load(std::memory_order_acquire)) {
            invalid_handle_calls_.fetch_add(1, std::memory_order_relaxed);
        } else if (is_delete && &info != GetThreadLocalTaskInfo()) {
            external_deletes_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    /**
     * @brief Whether @p info is blocked in a registered delay, notification
     * or queue wait
     */
    bool HasIdleWait(const TaskInfo* info) {
        std::lock_guard<std::mutex> lock(timeMutex_);
        for (const auto& [id, waiter] : waiters_) {
            if (waiter.owner == info && waiter.kind != WaitKind::kOther &&
                waiter.kind != WaitKind::kPark) {
                return true;
            }
        }
        return false;
    }

    static bool WaitingSendQueueHasRoom(const TaskInfo& task_info) {
        const QueueData* q =
            task_info.waiting_send_queue_.load(std::memory_order_acquire);
        return q != nullptr &&
               q->size.load(std::memory_order_acquire) < q->maxSize;
    }

    static uint32_t WaitingQueueSize(const TaskInfo& task_info) {
        const QueueData* q =
            task_info.waiting_queue_.load(std::memory_order_acquire);
        return q != nullptr ? q->size.load(std::memory_order_acquire) : 0;
    }

    /**
     * @brief A registered virtual-time wait
     */
    struct Waiter {
        std::condition_variable* cv;
        std::mutex*
            mutex;  ///< Mutex the waiter holds while checking its predicate
        uint64_t deadline;  ///< Virtual wake time in milliseconds
        WaitKind kind;
        TaskInfo* owner;  ///< nullptr for non-task threads
        bool* fired;      ///< Set under @ref mutex when advanceTime fires it
    };

    /**
     * @brief Register a virtual-time wait and return its id
     */
    uint64_t registerWait(std::condition_variable* cv, std::mutex* mutex,
                          uint64_t deadline, WaitKind kind, TaskInfo* owner,
                          bool* fired) {
        uint64_t id;
        {
            std::lock_guard<std::mutex> lock(timeMutex_);
            id = ++next_wait_id_;
            waiters_.emplace(id,
                             Waiter{cv, mutex, deadline, kind, owner, fired});
        }
        NotifyReblockWaiter();
        return id;
    }

    /**
     * @brief Remove a registered wait (no-op if advanceTime already woke it)
     */
    void unregisterWait(uint64_t id) {
        std::lock_guard<std::mutex> lock(timeMutex_);
        waiters_.erase(id);
    }

    /**
     * @brief Wake whoever waits in waitForTasksToReblock() to re-evaluate
     */
    void NotifyReblockWaiter() {
        { std::lock_guard<std::mutex> lock(tasks_blocked_mutex_); }
        tasks_blocked_cv_.notify_all();
    }

    /**
     * @brief Set a task's notification flag and wake it
     *
     * The flag is set under the task mutex that WaitForNotify() holds while
     * checking it, so the wake-up cannot be lost.
     */
    static void SetNotificationPending(TaskInfo& info) {
        std::lock_guard<std::mutex> lock(info.mutex);
        info.notification_pending.store(true, std::memory_order_release);
        info.notify_cv.notify_all();
    }

    /**
     * @brief Acknowledge a pending ResumeTask() once the task observes that it
     * is no longer suspended, wherever it observes it
     */
    static void AcknowledgeResume(TaskInfo& info) {
        if (info.resume_acknowledged.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(info.mutex);
        if (!info.suspended.load(std::memory_order_acquire)) {
            info.resume_acknowledged.store(true, std::memory_order_release);
            info.resume_ack_cv.notify_all();
        }
    }

    /**
     * @brief Set the virtual clock; caller holds timeMutex_
     */
    void SetVirtualTimeLocked(uint64_t time_ms) {
        virtualTimeMs_ = time_ms;
        virtualTimeMsAtomic_.store(time_ms, std::memory_order_release);
    }

    /**
     * @brief Earliest registered wait, ordered by (deadline, task key, id);
     * caller holds timeMutex_
     */
    std::map<uint64_t, Waiter>::iterator FindEarliestWaiterLocked() {
        auto best = waiters_.end();
        for (auto it = waiters_.begin(); it != waiters_.end(); ++it) {
            if (best == waiters_.end() || WaiterPrecedes(*it, *best)) {
                best = it;
            }
        }
        return best;
    }

    static bool WaiterPrecedes(const std::pair<const uint64_t, Waiter>& a,
                               const std::pair<const uint64_t, Waiter>& b) {
        if (a.second.deadline != b.second.deadline) {
            return a.second.deadline < b.second.deadline;
        }
        // Task waits precede non-task waits; tasks order by their stable key
        if ((a.second.owner == nullptr) != (b.second.owner == nullptr)) {
            return a.second.owner != nullptr;
        }
        if (a.second.owner && b.second.owner &&
            a.second.owner->order_key != b.second.owner->order_key) {
            return a.second.owner->order_key < b.second.owner->order_key;
        }
        return a.first < b.first;
    }

    /**
     * @brief Earliest active timer; caller holds timeMutex_
     */
    std::vector<TimerCallback>::iterator FindEarliestTimerLocked() {
        auto best = timerCallbacks_.end();
        for (auto it = timerCallbacks_.begin(); it != timerCallbacks_.end();
             ++it) {
            if (it->active && (best == timerCallbacks_.end() ||
                               it->expiryTime < best->expiryTime)) {
                best = it;
            }
        }
        return best;
    }

    /**
     * @brief Remove a wait and wake its thread; caller holds timeMutex_
     *
     * Notifies under the waiter's own mutex so the wake-up cannot fall
     * between the waiter's predicate check and its wait.
     */
    void WakeWaiterLocked(std::map<uint64_t, Waiter>::iterator it) {
        Waiter waiter = it->second;
        waiters_.erase(it);
        std::lock_guard<std::mutex> lock(*waiter.mutex);
        *waiter.fired = true;
        waiter.cv->notify_all();
    }

    /**
     * @brief Whether a task is idle: blocked until an external event and with
     * no event already pending for it. Caller holds timeMutex_ and tasksMutex_.
     *
     * @param info The task
     * @param idle_wait Whether the task has a registered delay, notification
     *        or queue wait
     * @param park_wait Whether the task has a registered park wait
     */
    static bool IsTaskIdle(const TaskInfo& info, bool idle_wait,
                           bool park_wait) {
        if (info.stop_requested.load(std::memory_order_acquire) ||
            info.exited.load(std::memory_order_acquire)) {
            return true;
        }
        bool suspended = info.suspended.load(std::memory_order_acquire);
        if (!suspended &&
            info.notification_pending.load(std::memory_order_acquire)) {
            return false;
        }
        if (WaitingQueueSize(info) > 0 || WaitingSendQueueHasRoom(info)) {
            return false;
        }
        if (suspended) {
            return park_wait || idle_wait ||
                   info.suspension_acknowledged.load(std::memory_order_acquire);
        }
        return idle_wait;
    }

    /**
     * @brief Name of the first task that is not idle, or empty if every task
     * is idle. Caller holds timeMutex_ and tasksMutex_.
     */
    std::string FindBusyTaskLocked() const {
        std::map<const TaskInfo*, std::pair<bool, bool>> waits;
        for (const auto& [id, waiter] : waiters_) {
            if (waiter.owner == nullptr) {
                continue;
            }
            auto& flags = waits[waiter.owner];
            if (waiter.kind == WaitKind::kPark) {
                flags.second = true;
            } else if (waiter.kind != WaitKind::kOther) {
                flags.first = true;
            }
        }
        for (const auto& [thread_ptr, task_info] : tasks_) {
            auto it = waits.find(&task_info);
            bool idle_wait = it != waits.end() && it->second.first;
            bool park_wait = it != waits.end() && it->second.second;
            if (!IsTaskIdle(task_info, idle_wait, park_wait)) {
                return task_info.name.empty() ? "unnamed" : task_info.name;
            }
        }
        return {};
    }

    /**
     * @brief Processor time the test program has used, in milliseconds
     *
     * @param now The current time, used where the platform has no clock of
     *        the processor time of a process
     */
    static uint64_t ProcessCpuTimeMs(
        std::chrono::steady_clock::time_point now) {
#if defined(__unix__) || defined(__APPLE__)
        timespec used{};
        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &used) == 0) {
            return static_cast<uint64_t>(used.tv_sec) * 1000u +
                   static_cast<uint64_t>(used.tv_nsec) / 1000000u;
        }
#endif
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch())
                .count());
    }

    void LogReblockTimeout(const std::string& busy_task) {
        LOG_ERROR(
            "MOCK: reblock timeout at virtual time %llu ms: task '%s' did "
            "not block again within %u ms of processor time",
            (unsigned long long)virtualTimeMsAtomic_.load(
                std::memory_order_acquire),
            busy_task.c_str(), kReblockTimeoutMs);
    }

   public:
    /**
     * @brief Wait for tasks that were just woken to re-block
     *
     * This ensures deterministic virtual time behavior by waiting for tasks
     * to process their work and re-enter a wait state before allowing
     * further time advancement.
     *
     * The budget is processor time of the test program, so a program that
     * shares its core with others is given the time its tasks need. A task
     * that keeps running uses the budget up at full speed. A task that
     * waits on something outside the mock uses none, and is reported when
     * kReblockStallFactor times the budget has passed on the wall clock.
     *
     * @param timeout_ms Budget in milliseconds
     */
    void waitForTasksToReblock(uint32_t timeout_ms = 100) {
        const auto start = std::chrono::steady_clock::now();
        const auto stall_deadline =
            start +
            std::chrono::milliseconds(static_cast<uint64_t>(timeout_ms) *
                                      kReblockStallFactor);
        const uint64_t cpu_start_ms = ProcessCpuTimeMs(start);
        std::string busy_task;
        auto all_idle = [this, &busy_task]() {
            std::lock_guard<std::mutex> time_lock(timeMutex_);
            std::lock_guard<std::timed_mutex> tasks_lock(tasksMutex_);
            busy_task = FindBusyTaskLocked();
            return busy_task.empty();
        };
        std::unique_lock<std::mutex> lock(tasks_blocked_mutex_);
        while (true) {
            if (tasks_blocked_cv_.wait_for(lock, std::chrono::milliseconds(1),
                                           all_idle)) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= stall_deadline ||
                ProcessCpuTimeMs(now) - cpu_start_ms >= timeout_ms) {
                break;
            }
        }
        lock.unlock();
        reblock_timeouts_.fetch_add(1, std::memory_order_relaxed);
        LogReblockTimeout(busy_task);
    }

    /**
     * @brief Number of event steps that could not complete deterministically
     * since the last reset: reblock timeouts (a woken task kept running past
     * kReblockTimeoutMs) and instants with more than kMaxEventsPerInstant
     * events. After such a step the order of task execution depends on
     * thread scheduling.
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
     * another thread, a task whose function had not returned
     *
     * On FreeRTOS such a call kills the task wherever it is, including while
     * it holds a lock.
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
     * @brief Set a function that DeleteTask() calls on the deleting thread
     * right after it joined the task's thread, while the task is still
     * registered. For tests of the mock itself; pass an empty function to
     * remove it. Set it only while no task is being deleted.
     */
    void SetTaskJoinedHookForTest(std::function<void()> hook) {
        task_joined_hook_ = std::move(hook);
    }

    /**
     * @brief Whether a non-task thread is blocked in a virtual-time wait
     *
     * Such a wait ends only when its condition holds or advanceTime() reaches
     * its deadline, so the thread that drives the clock uses this to advance
     * time while a helper thread waits.
     */
    bool HasExternalWait() {
        std::lock_guard<std::mutex> lock(timeMutex_);
        for (const auto& [id, waiter] : waiters_) {
            if (waiter.owner == nullptr) {
                return true;
            }
        }
        return false;
    }

    // Task watchdog

    /**
     * @brief A task that stayed subscribed for longer than the watchdog
     * timeout without feeding
     */
    struct WatchdogTrip {
        std::string task_name;     ///< Name given at CreateTask()
        std::string node_address;  ///< Node the task belongs to
        uint64_t time_ms;          ///< Time at which the trip was seen
        uint64_t last_feed_ms;     ///< Time of the task's last feed
    };

    /**
     * @brief Calls made on the task watchdog since ResetWatchdog()
     */
    struct WatchdogStats {
        uint32_t subscribes = 0;    ///< Tasks put under the watchdog
        uint32_t unsubscribes = 0;  ///< Tasks taken out of the watchdog
        uint32_t feeds = 0;         ///< Feeds of subscribed tasks
        uint32_t pauses = 0;        ///< WatchdogPauseAll() calls
        uint32_t resumes = 0;       ///< WatchdogResumeAll() calls
    };

    bool WatchdogSubscribe(TaskHandle_t task = nullptr) override {
        TaskInfo* info = WatchdogTaskInfo(task);
        if (!info) {
            return false;
        }
        const bool self = info == GetThreadLocalTaskInfo();
        const uint64_t now = WatchdogNowMs();
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        auto [it, inserted] = watchdog_tasks_.try_emplace(info);
        if (inserted) {
            it->second.name = info->name;
            it->second.last_feed_ms = now;
            ++watchdog_stats_.subscribes;
            watchdog_task_count_.fetch_add(1, std::memory_order_relaxed);
        }
        if (self && it->second.node_address.empty()) {
            it->second.node_address = GetCurrentTaskNodeAddress();
        }
        return true;
    }

    void WatchdogUnsubscribe(TaskHandle_t task = nullptr) override {
        if (TaskInfo* info = WatchdogTaskInfo(task)) {
            ForgetWatchdogTask(info, /*count=*/true);
        }
    }

    /**
     * @brief Restart the timeout of the calling task
     *
     * A feed that comes later than the timeout is recorded as a trip first.
     */
    void WatchdogFeed() override {
        TaskInfo* info = GetThreadLocalTaskInfo();
        if (!info) {
            return;
        }
        const uint64_t now = WatchdogNowMs();
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        auto it = watchdog_tasks_.find(info);
        if (it == watchdog_tasks_.end()) {
            return;
        }
        if (it->second.node_address.empty()) {
            it->second.node_address = GetCurrentTaskNodeAddress();
        }
        RecordWatchdogTripLocked(it->second, now);
        it->second.last_feed_ms = now;
        it->second.tripped = false;
        ++watchdog_stats_.feeds;
    }

    /**
     * @brief Stop watching the tasks of the calling task's node
     */
    void WatchdogPauseAll() override {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        watchdog_paused_nodes_.insert(GetCurrentTaskNodeAddress());
        ++watchdog_stats_.pauses;
    }

    /**
     * @brief Watch the tasks of the calling task's node again
     */
    void WatchdogResumeAll() override {
        const std::string node = GetCurrentTaskNodeAddress();
        const uint64_t now = WatchdogNowMs();
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        watchdog_paused_nodes_.erase(node);
        for (auto& [info, entry] : watchdog_tasks_) {
            if (entry.node_address == node) {
                entry.last_feed_ms = now;
            }
        }
        ++watchdog_stats_.resumes;
    }

    uint32_t GetWatchdogTimeoutMs() override {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        return watchdog_timeout_ms_;
    }

    /**
     * @brief Set the timeout of the simulated task watchdog
     *
     * @param timeout_ms Timeout in milliseconds, 0 for a platform without a
     *        task watchdog
     */
    void SetWatchdogTimeoutMs(uint32_t timeout_ms) {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        watchdog_timeout_ms_ = timeout_ms;
    }

    /**
     * @brief Record a trip for every subscribed task whose last feed is
     * older than the timeout
     *
     * advanceTime() calls it after every event, so a starved task is seen at
     * the first event after its deadline. A task is reported once until it
     * feeds again.
     */
    void CheckWatchdog() {
        if (watchdog_task_count_.load(std::memory_order_relaxed) == 0) {
            return;
        }
        const uint64_t now = WatchdogNowMs();
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        for (auto& [info, entry] : watchdog_tasks_) {
            RecordWatchdogTripLocked(entry, now);
        }
    }

    /**
     * @brief Trips recorded since ResetWatchdog()
     */
    std::vector<WatchdogTrip> GetWatchdogTrips() {
        CheckWatchdog();
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        return watchdog_trips_;
    }

    /**
     * @brief Names of the tasks of a node that are subscribed now
     *
     * @param node_address Node address, empty for every node
     */
    std::vector<std::string> GetWatchedTaskNames(
        const std::string& node_address = "") {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        std::vector<std::string> names;
        for (const auto& [info, entry] : watchdog_tasks_) {
            if (node_address.empty() || entry.node_address == node_address) {
                names.push_back(entry.name);
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    /**
     * @brief Whether WatchdogPauseAll() is in effect for a node
     */
    bool IsWatchdogPaused(const std::string& node_address) {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        return watchdog_paused_nodes_.count(node_address) != 0;
    }

    WatchdogStats GetWatchdogStats() {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        return watchdog_stats_;
    }

    /**
     * @brief Forget trips, counters and pauses, and restore the default
     * timeout; subscriptions of running tasks stay
     */
    void ResetWatchdog() {
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        watchdog_trips_.clear();
        watchdog_stats_ = {};
        watchdog_paused_nodes_.clear();
        watchdog_timeout_ms_ = kDefaultWatchdogTimeoutMs;
    }

   private:
    struct TaskInfo {
        std::string name;
        uint32_t stack_size = 0;
        uint32_t priority = 0;
        uint32_t stack_watermark = 0;

        // For notification support
        std::atomic<bool> notification_pending{false};
        std::condition_variable notify_cv;

        std::mutex mutex;
        std::condition_variable cv;
        std::atomic<bool> suspended{false};
        std::atomic<bool> stop_requested{false};

        // For suspend/resume acknowledgment
        std::atomic<bool> suspension_acknowledged{false};
        std::atomic<bool> resume_acknowledged{false};
        std::condition_variable suspend_ack_cv;
        std::condition_variable resume_ack_cv;

        // For delay interruption support
        std::atomic<bool> delay_interrupted{false};
        std::condition_variable delay_cv;

        // For logging context
        char node_address[8] = {};

        // For tracking queue condition variables the task is waiting on
        std::vector<std::condition_variable*> waiting_on_queue_cvs;
        std::atomic<int> queue_cv_count_{
            0};  // mirrors waiting_on_queue_cvs.size()
        std::atomic<QueueData*> waiting_queue_{
            nullptr};  // queue this task is blocked on in ReceiveFromQueue
        std::atomic<QueueData*> waiting_send_queue_{
            nullptr};  // full queue this task is blocked on in SendToQueue

        // Stable ordering key for tasks woken at the same virtual instant
        std::string order_key;

        // Set once the task function has returned
        std::atomic<bool> exited{false};
        /// Stopped by PowerOffNodeTasks(); its handle may still be deleted
        std::atomic<bool> powered_off{false};

        // For timed-join in DeleteTask()
        std::shared_ptr<std::promise<void>> exit_signal;
        std::shared_future<void> exit_future;

        // Real stack-usage tracking: captured at task entry via
        // __builtin_frame_address(0). Sampling happens inside hot RTOS paths
        // (e.g. ShouldStopOrPause) and updates peak_stack_used. If
        // peak_stack_used >= stack_size, the test aborts with a clear message.
        std::atomic<uintptr_t> stack_base_addr{0};
        std::atomic<uint32_t> peak_stack_used{0};
    };

    /// Current time mode (real or virtual); written under timeMutex_, read
    /// without it by task threads
    std::atomic<TimeMode> timeMode_;
    uint64_t
        virtualTimeMs_;  ///< Virtual time counter in milliseconds (written under timeMutex_)
    std::atomic<uint64_t> virtualTimeMsAtomic_{
        0};  ///< Atomic mirror of virtualTimeMs_ for lock-free reads
    mutable std::mutex
        timeMutex_;  ///< Mutex protecting time-related operations

    // Per-node clocks and deep sleep (guarded by node_clock_mutex_)
    /// Delay a deep-sleeping task waits in, until the test powers it off
    static constexpr uint32_t kDeepSleepParkMs = 60'000;
    std::mutex node_clock_mutex_;
    std::vector<DeepSleepRequest> deep_sleep_requests_;
    std::map<std::string, int64_t> persistent_clock_offsets_us_;
    std::map<std::string, uint32_t> node_tick_offsets_ms_;
    /// Clock of each light-sleeping node, which stands still
    std::map<std::string, uint32_t> frozen_ticks_ms_;
    std::map<std::string, int32_t> sleep_clock_errors_ppm_;
    /// Longest real time each node light-sleeps, 0 for no limit
    std::map<std::string, uint32_t> light_sleep_wake_after_ms_;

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

    /// Fast path of getTickCount() while no node has a tick offset or sleeps
    std::atomic<bool> has_node_tick_offsets_{false};

    std::map<uint64_t, Waiter> waiters_;  ///< Virtual-time waits by id
    uint64_t next_wait_id_ = 0;
    std::vector<TimerCallback> timerCallbacks_;  ///< Timer callbacks

    std::map<std::thread*, TaskInfo> tasks_;
    /// Tasks DeleteTask gave up waiting for; their state is kept until the
    /// thread exits. Guarded by tasksMutex_.
    std::list<std::map<std::thread*, TaskInfo>::node_type> detached_tasks_;
    mutable std::timed_mutex tasksMutex_;

    // Task watchdog (guarded by watchdog_mutex_)
    struct WatchdogEntry {
        std::string name;
        std::string node_address;
        uint64_t last_feed_ms = 0;
        bool tripped = false;  ///< Reported and not fed since
    };

    /// Timeout of the ESP-IDF task watchdog as the Arduino core builds it
    static constexpr uint32_t kDefaultWatchdogTimeoutMs = 5000;
    std::mutex watchdog_mutex_;
    std::map<const TaskInfo*, WatchdogEntry> watchdog_tasks_;
    std::set<std::string> watchdog_paused_nodes_;
    std::vector<WatchdogTrip> watchdog_trips_;
    WatchdogStats watchdog_stats_;
    uint32_t watchdog_timeout_ms_ = kDefaultWatchdogTimeoutMs;
    /// Mirrors watchdog_tasks_.size() for the fast path of CheckWatchdog()
    std::atomic<uint32_t> watchdog_task_count_{0};

    /// Time the watchdog measures with: virtual or real milliseconds
    uint64_t WatchdogNowMs() {
        if (timeMode_ == TimeMode::kRealTime) {
            return static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
        }
        return virtualTimeMsAtomic_.load(std::memory_order_acquire);
    }

    /// Task entry for a handle, or for the calling task when it is nullptr
    TaskInfo* WatchdogTaskInfo(TaskHandle_t task) {
        if (!task) {
            return GetThreadLocalTaskInfo();
        }
        std::lock_guard<std::timed_mutex> lock(tasksMutex_);
        auto it = tasks_.find(static_cast<std::thread*>(task));
        return it == tasks_.end() ? nullptr : &it->second;
    }

    /// Take a task out of the watchdog
    void ForgetWatchdogTask(const TaskInfo* info, bool count = false) {
        if (!info) {
            return;
        }
        std::lock_guard<std::mutex> lock(watchdog_mutex_);
        if (watchdog_tasks_.erase(info) != 0) {
            watchdog_task_count_.fetch_sub(1, std::memory_order_relaxed);
            if (count) {
                ++watchdog_stats_.unsubscribes;
            }
        }
    }

    /// Record a trip when the entry is watched and its last feed is older
    /// than the timeout
    void RecordWatchdogTripLocked(WatchdogEntry& entry, uint64_t now) {
        if (entry.tripped || watchdog_timeout_ms_ == 0 ||
            watchdog_paused_nodes_.count(entry.node_address) != 0 ||
            now - entry.last_feed_ms <= watchdog_timeout_ms_) {
            return;
        }
        entry.tripped = true;
        watchdog_trips_.push_back(
            {entry.name, entry.node_address, now, entry.last_feed_ms});
    }

    /// Tasks created per (creator node address, task name); keys of tasks
    /// with the same name order by creation. Guarded by tasksMutex_
    std::map<std::string, uint32_t> task_name_counts_;
    std::vector<void (*)()> registeredISRs_;
    std::mutex isrMutex_;

    // PRNG for GetRandom()
    uint32_t prng_seed_ = kDefaultRandomSeed;
    std::map<std::string, std::mt19937> prng_streams_;  ///< Streams per key
    std::uniform_int_distribution<uint32_t> prng_distribution_;
    std::mutex prng_mutex_;

    std::atomic<int> pending_queue_items_{0};  ///< items sitting in all queues
    std::condition_variable tasks_blocked_cv_;
    std::mutex tasks_blocked_mutex_;

    std::atomic<uint32_t> reblock_timeouts_{0};
    std::atomic<uint32_t> invalid_handle_calls_{0};
    std::atomic<uint32_t> external_deletes_{0};

    /// Called by DeleteTask() after the join, see SetTaskJoinedHookForTest()
    std::function<void()> task_joined_hook_;

    /// Real-time poll interval of virtual-time waits
    static constexpr uint32_t kWaitPollMs = 20;
    /// Real-time bound on waiting for a task to acknowledge a suspension
    static constexpr uint32_t kSuspendAckTimeoutMs = 100;
    /// Real-time bound on waiting for a task to acknowledge a resume
    static constexpr uint32_t kResumeAckTimeoutMs = 500;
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

#endif  // LORAMESHER_BUILD_NATIVE