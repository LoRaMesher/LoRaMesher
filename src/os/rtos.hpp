/**
 * @file src/os/rtos.hpp
 * @brief Common RTOS interface
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "config/system_config.hpp"

namespace loramesher {
namespace os {

#ifdef LORAMESHER_BUILD_ARDUINO
#define ISR_ATTR void ICACHE_RAM_ATTR
#define MAX_DELAY portMAX_DELAY
using TaskHandle_t = TaskHandle_t;
using QueueHandle_t = QueueHandle_t;
using TaskFunction_t = TaskFunction_t;
using SemaphoreHandle_t = SemaphoreHandle_t;
#else
#define ISR_ATTR void
#define MAX_DELAY 0xFFFFFFFF
using TaskHandle_t = void*;
using QueueHandle_t = void*;
using TaskFunction_t = std::function<void(void*)>;
using SemaphoreHandle_t = void*;
#endif

/**
 * @brief Queue operations result
 */
enum class QueueResult {
    kOk,       ///< Operation successful
    kTimeout,  ///< Operation timed out
    kFull,     ///< Queue is full
    kEmpty,    ///< Queue is empty
    kError     ///< Generic error
};

/**
 * @brief Task state enumeration
 */
enum class TaskState {
    kRunning,    ///< Task is running
    kReady,      ///< Task is ready to run
    kBlocked,    ///< Task is blocked
    kSuspended,  ///< Task is suspended
    kDeleted,    ///< Task is deleted
    kUnknown     ///< Task state is unknown
};

/**
 * @brief Task statistics structure
 */
struct TaskStats {
    std::string name;         ///< Task name
    TaskState state;          ///< Task state
    uint32_t stackWatermark;  ///< Minimum stack watermark
    uint32_t runtime;         ///< Task runtime in milliseconds
};

/**
 * @class RTOS
 * @brief Abstract RTOS interface
 */
class RTOS {
   public:
    /**
     * @brief Get the RTOS singleton.
     *
     * The singleton is eagerly constructed at static-initialization time,
     * so this is safe to call from any *runtime* context — including from
     * worker tasks and ISRs — without any prior initialization step.
     *
     * Not safe from another translation unit's static initializer: cross-TU
     * static-init order is unspecified by the C++ standard, so a global in
     * another file whose constructor calls GetRTOS() may observe the
     * pointer before this TU's eager init has run. No library code does
     * this; if you add such a global, hoist the call into main()/setup()
     * or the first runtime entry point instead.
     */
    static RTOS& instance();

    /**
     * @brief Create a new task
     * @param stackSize Stack size in bytes
     */
    virtual bool CreateTask(TaskFunction_t taskFunction, const char* name,
                            uint32_t stackSize, void* parameters,
                            uint32_t priority, TaskHandle_t* taskHandle) = 0;

    /**
     * @brief Delete a task
     * @param taskHandle Handle of task to delete, nullptr for current task
     */
    virtual void DeleteTask(TaskHandle_t taskHandle) = 0;

    /**
     * @brief Suspends a task's execution with confirmation
     * @param taskHandle Handle to the task to be suspended
     * @return true if task was successfully suspended, false otherwise
     */
    virtual bool SuspendTask(TaskHandle_t taskHandle) = 0;

    /**
     * @brief Resumes a suspended task with confirmation
     * @param taskHandle Handle to the task to be resumed
     * @return true if task was successfully resumed, false otherwise
     */
    virtual bool ResumeTask(TaskHandle_t taskHandle) = 0;

    /**
     * @brief Create a queue
     * @param length Maximum number of items queue can hold
     * @param itemSize Size of each item in bytes
     * @return Queue handle or nullptr if creation failed
     */
    virtual QueueHandle_t CreateQueue(uint32_t length, uint32_t itemSize) = 0;

    /**
     * @brief Delete a queue
     * @param queue Handle of queue to delete
     */
    virtual void DeleteQueue(QueueHandle_t queue) = 0;

    /**
     * @brief Send item to queue
     * @param queue Queue handle
     * @param item Pointer to item to send
     * @param timeout Timeout in milliseconds, 0 for no wait
     * @return Operation result
     */
    virtual QueueResult SendToQueue(QueueHandle_t queue, const void* item,
                                    uint32_t timeout) = 0;

    /**
     * @brief Send item to queue from ISR
     * @param queue Queue handle
     * @param item Pointer to item to send
     * @param timeout Timeout in milliseconds, 0 for no wait
     * @return Operation result
     */
    virtual QueueResult SendToQueueISR(QueueHandle_t queue,
                                       const void* item) = 0;

    /**
     * @brief Receive item from queue
     * @param queue Queue handle
     * @param buffer Buffer to store received item
     * @param timeout Timeout in milliseconds, 0 for no wait
     * @return Operation result
     */
    virtual QueueResult ReceiveFromQueue(QueueHandle_t queue, void* buffer,
                                         uint32_t timeout) = 0;

    /**
     * @brief Get items available in queue
     * @param queue Queue handle
     * @return Number of items in queue
     */
    virtual uint32_t getQueueMessagesWaiting(QueueHandle_t queue) = 0;

    /**
     * @brief Notifies the task from ISR
     * @param task_handle TaskHandle to be notified
     */
    virtual void NotifyTaskFromISR(TaskHandle_t task_handle) = 0;

    /**
     * @brief Notifies the task
     * @param task_handle TaskHandle to be notified
     * @param value Value to send with notification
     * @return Operation result
     */
    virtual QueueResult NotifyTask(TaskHandle_t task_handle,
                                   uint32_t value) = 0;

    /**
     * @brief Wait for a notification of the calling task
     * @param timeout Longest wait in milliseconds, MAX_DELAY for no limit
     * @return kOk when notified, kTimeout when the time passed
     */
    virtual QueueResult WaitForNotify(uint32_t timeout) = 0;

    /**
     * @brief Delay task execution
     * @param ms Delay in milliseconds
     */
    virtual void delay(uint32_t ms) = 0;

    /**
     * @brief Put the MCU into light sleep for a given duration
     *
     * On embedded targets (ESP32) reduces power beyond task blocking.
     * On native/desktop this is a no-op — virtual time handles slot timing.
     * The sleep can end before @p ms when another wake-up source fires.
     * On ESP32 the FreeRTOS tick count stands still during the sleep and is
     * not advanced afterwards: delay() and the timeouts of the queue,
     * semaphore and notification waits count awake time only, while
     * getTickCount() keeps counting.
     * @param ms Sleep duration in milliseconds
     * @return Milliseconds slept as counted by the sleep clock, at most @p ms
     */
    virtual uint32_t LightSleep(uint32_t ms) = 0;

    /**
     * @brief Get current tick count
     * @return Current tick count
     */
    virtual uint32_t getTickCount() = 0;

    /**
     * @brief Time of a clock that keeps running through deep sleep
     *
     * Only differences between two readings are meaningful. The default has
     * no such clock and uses the tick count, which restarts after a reset.
     *
     * @return Clock time in microseconds
     */
    virtual uint64_t GetPersistentTimeUs() {
        return static_cast<uint64_t>(getTickCount()) * 1000ULL;
    }

    /**
     * @brief Make getTickCount() continue from @p tick_ms at this instant
     *
     * After a deep sleep the tick count restarts near 0; calling this with the
     * tick count the node had before sleeping plus the time slept keeps every
     * stored timestamp valid. Affects only the calling node on the mock.
     *
     * @param tick_ms Tick count the clock must read now
     */
    virtual void ContinueTickCountFrom(uint32_t /* tick_ms */) {}

    /**
     * @brief Put the MCU into deep sleep for @p ms milliseconds
     *
     * On ESP32 this does not return: the device resets when it wakes up. The
     * default only light-sleeps.
     *
     * @param ms Sleep duration in milliseconds
     */
    virtual void DeepSleep(uint32_t ms) { LightSleep(ms); }

    /**
     * @brief Start the RTOS scheduler
     */
    virtual void StartScheduler() = 0;

    /**
     * @brief Get stack high watermark for a task
     * @param taskHandle Task handle
     * @return Stack watermark in bytes
     */
    virtual uint32_t getTaskStackWatermark(TaskHandle_t taskHandle) = 0;

    /**
     * @brief Get current state of a task
     * @param taskHandle Task handle
     * @return Current task state
     */
    virtual TaskState getTaskState(TaskHandle_t taskHandle) = 0;

    /**
     * @brief Get statistics for all tasks
     * @return Vector of task statistics
     */
    virtual std::vector<TaskStats> getSystemTaskStats() = 0;

    /**
     * @brief Convert task state to string representation
     * 
     * @param state Task state to convert
     * @return const char* String representation of the state
     */
    static const char* getTaskStateString(TaskState state) {
        switch (state) {
            case TaskState::kRunning:
                return "Running";
            case TaskState::kReady:
                return "Ready";
            case TaskState::kBlocked:
                return "Blocked";
            case TaskState::kSuspended:
                return "Suspended";
            case TaskState::kDeleted:
                return "Deleted";
            default:
                return "Unknown";
        }
    }

    /**
     * @brief Register an ISR callback
     * @param callback Static function pointer to the ISR
     * @param pin Pin number to attach the ISR to (default: 0)
     * @param mode Interrupt mode (default: 0)
     * @return Handle to the registered ISR
     */
    virtual void* RegisterISR(void (*callback)(), uint8_t pin = 0,
                              int mode = 0) = 0;

    /**
     * @brief Template method to register class member ISR
     * @tparam T Class type
     * @param instance Pointer to class instance
     * @param member Pointer to member function
     * @return Handle to the registered ISR
     */
    template <typename T>
    void* registerClassISR(T* instance, void (T::*member)()) {
        // TODO: Implement class member ISR registration
        // // Store the instance and member function
        // static T* storedInstance = instance;
        // static void (T::*storedMember)() = member;

        // // Create a static wrapper function
        // static auto wrapper = []() ISR_ATTR {
        //     (storedInstance->*storedMember)();
        // };

        // return RegisterISR(wrapper);
        (instance);
        (member);
        return nullptr;
    }

    /**
     * @brief Creates a binary semaphore
     * @return Handle to the created semaphore
     */
    virtual SemaphoreHandle_t CreateBinarySemaphore() = 0;

    /**
     * @brief Creates a counting semaphore
     * @param maxCount Maximum count value
     * @param initialCount Initial count value
     * @return Handle to the created semaphore
     */
    virtual SemaphoreHandle_t CreateCountingSemaphore(
        uint32_t maxCount, uint32_t initialCount) = 0;

    /**
     * @brief Deletes a semaphore
     * @param semaphore Handle to the semaphore to delete
     */
    virtual void DeleteSemaphore(SemaphoreHandle_t semaphore) = 0;

    /**
     * @brief Takes (acquires) a semaphore
     * @param semaphore Handle to the semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    virtual bool TakeSemaphore(SemaphoreHandle_t semaphore,
                               uint32_t timeout) = 0;

    /**
     * @brief Gives (releases) a semaphore
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    virtual bool GiveSemaphore(SemaphoreHandle_t semaphore) = 0;

    /**
     * @brief Gives (releases) a semaphore from an ISR context
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    virtual bool GiveSemaphoreFromISR(SemaphoreHandle_t semaphore) = 0;

    /**
     * @brief Creates a system-level lock that always uses real-time
     *
     * System semaphores are intended for infrastructure operations (logging,
     * internal state management) that should not be affected by virtual time
     * in testing scenarios. They always use wall-clock time regardless of
     * time mode setting.
     *
     * The lock is a mutex: it is created available, the task that takes it
     * is the one that gives it back, and it must not be used from an
     * interrupt handler. On ESP32/FreeRTOS it is a mutex with priority
     * inheritance. On desktop mock it is a timed mutex that bypasses virtual
     * time mode.
     *
     * @return Handle to the created system semaphore
     */
    virtual SemaphoreHandle_t CreateSystemSemaphore() = 0;

    /**
     * @brief Takes a system semaphore (always uses real-time)
     *
     * This is specifically for system semaphores created with CreateSystemSemaphore().
     * Using this on a regular semaphore may produce an error in debug builds.
     *
     * @param semaphore Handle to the system semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    virtual bool TakeSystemSemaphore(SemaphoreHandle_t semaphore,
                                     uint32_t timeout) = 0;

    /**
     * @brief Gives a system semaphore
     *
     * This is specifically for system semaphores created with CreateSystemSemaphore().
     * Using this on a regular semaphore may produce an error in debug builds.
     *
     * @param semaphore Handle to the system semaphore
     * @return true if successful, false otherwise
     */
    virtual bool GiveSystemSemaphore(SemaphoreHandle_t semaphore) = 0;

    /**
     * @brief Deletes a system semaphore
     *
     * This is specifically for system semaphores created with CreateSystemSemaphore().
     * Properly deallocates the underlying synchronization primitive.
     *
     * @param semaphore Handle to the system semaphore to delete
     */
    virtual void DeleteSystemSemaphore(SemaphoreHandle_t semaphore) = 0;

    /**
     * @brief Check if current task should pause or exit
     *
     * @return true if task should stop, false to continue
     */
    virtual bool ShouldStopOrPause() = 0;

    /**
     * @brief Cross-platform thread/task yield function
     * 
     * Allows a task to yield execution to other tasks of equal priority.
     */
    virtual void YieldTask() = 0;

    /**
     * @brief Generate a random 32-bit unsigned integer
     * @return uint32_t Random value
     */
    virtual uint32_t GetRandom() = 0;

    /**
     * @brief Set the node address for the current task
     * @param address The node address (e.g., "0x1001"), max 7 chars
     */
    virtual void SetCurrentTaskNodeAddress(const char* address) = 0;

    /**
     * @brief Get the node address for the current task
     * @return The node address, or "" if not set. Valid until next Set call.
     */
    virtual const char* GetCurrentTaskNodeAddress() const = 0;

    /**
     * @brief Put a task under the platform's task watchdog
     *
     * Once subscribed, the task has to call WatchdogFeed() within the
     * watchdog timeout, or the platform reports it (on ESP-IDF: panic and
     * restart, as configured there). Subscribing a task twice is harmless.
     * While WatchdogPauseAll() is in effect the subscription is recorded
     * and takes effect at WatchdogResumeAll().
     *
     * @param task The task, nullptr for the calling task
     * @return true if the task is, or will be at WatchdogResumeAll(),
     *         watched. false on a platform without a task watchdog
     */
    virtual bool WatchdogSubscribe(TaskHandle_t task = nullptr) {
        (void)task;
        return false;
    }

    /**
     * @brief Take a task out of the platform's task watchdog
     *
     * Harmless for a task that is not subscribed.
     *
     * @param task The task, nullptr for the calling task
     */
    virtual void WatchdogUnsubscribe(TaskHandle_t task = nullptr) {
        (void)task;
    }

    /**
     * @brief Restart the watchdog timeout of the calling task
     *
     * Does nothing for a task that is not subscribed.
     */
    virtual void WatchdogFeed() {}

    /**
     * @brief Stop watching every subscribed task, before the MCU sleeps
     *
     * No task runs while the MCU sleeps, so none could feed.
     */
    virtual void WatchdogPauseAll() {}

    /**
     * @brief Watch the subscribed tasks again, each with a fresh timeout
     */
    virtual void WatchdogResumeAll() {}

    /**
     * @brief Timeout the platform's task watchdog was built with
     *
     * @return Timeout in milliseconds, 0 when the platform has no task
     *         watchdog or its timeout is not known
     */
    virtual uint32_t GetWatchdogTimeoutMs() { return 0; }

   protected:
    RTOS() = default;
    virtual ~RTOS() = default;
};

}  // namespace os
}  // namespace loramesher