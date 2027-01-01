/**
 * @file rtos_freertos.hpp
 * @brief FreeRTOS implementation of RTOS interface
 */
#pragma once

#include "config/system_config.hpp"
#include "os/tick_conversion.hpp"

#ifdef LORAMESHER_BUILD_ARDUINO

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#ifdef ARDUINO_ARCH_ESP32
#include <driver/uart.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#if __has_include(<esp_rtc_time.h>)
#include <esp_rtc_time.h>
#elif defined(CONFIG_IDF_TARGET_ESP32)
#include "esp32/rtc.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
#include "esp32s2/rtc.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
#include "esp32s3/rtc.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include "esp32c3/rtc.h"
#endif
#endif

#include <atomic>

#include "config/task_config.hpp"
#include "os/rtos.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace os {

/**
 * @brief Convert a stack size in bytes to the port's stack-depth unit
 *
 * ESP-IDF counts stack depth in bytes (StackType_t is uint8_t); vanilla
 * FreeRTOS counts it in StackType_t words.
 */
constexpr uint32_t StackBytesToDepth(uint32_t bytes) {
    return bytes / sizeof(StackType_t);
}

/**
 * @brief Convert a port stack depth (e.g. a high-water mark) to bytes
 */
constexpr uint32_t StackDepthToBytes(uint32_t depth) {
    return depth * sizeof(StackType_t);
}

class RTOSFreeRTOS : public RTOS {
   private:
    struct TaskData {
        TaskFunction_t function;
        void* parameters;
    };

    /**
     * @brief Static wrapper function for FreeRTOS tasks
     * @param pvParameters Pointer to TaskParams structure
     */
    static void taskWrapper(void* pvParameters) {
        auto* taskData = static_cast<TaskData*>(pvParameters);
        if (taskData && taskData->function) {
            taskData->function(taskData->parameters);
        }
        // Clean up
        if (taskData) {
            delete taskData;
        }
        RTOS::instance().WatchdogUnsubscribe(nullptr);
        vTaskDelete(nullptr);
    }

   public:
    /**
     * @brief FreeRTOS implementation of task creation
     */
    bool CreateTask(TaskFunction_t taskFunction, const char* name,
                    uint32_t stackSize, void* parameters, uint32_t priority,
                    TaskHandle_t* taskHandle) override {
        if (!taskFunction || !name) {
            return false;
        }

        // Create parameter structure on heap
        auto* taskData =
            new TaskData{.function = taskFunction, .parameters = parameters};

        // Create the task
        BaseType_t result =
            xTaskCreate(taskWrapper, name, StackBytesToDepth(stackSize),
                        taskData, priority, taskHandle);

        if (result != pdPASS) {
            delete taskData;
        }

        return (result == pdPASS);
    }

    void DeleteTask(TaskHandle_t taskHandle) override {
        WatchdogUnsubscribe(taskHandle);
        vTaskDelete(taskHandle);
    }

    bool SuspendTask(TaskHandle_t taskHandle) override {
        vTaskSuspend(taskHandle);
        return true;
    }

    bool ResumeTask(TaskHandle_t taskHandle) override {
        vTaskResume(taskHandle);
        return true;
    }

    QueueHandle_t CreateQueue(uint32_t length, uint32_t itemSize) override {
        // Ensure minimum item size and alignment
        itemSize = ((itemSize + 3) & ~3);  // Align to 4 bytes
        return xQueueCreate(length, itemSize);
    }

    void DeleteQueue(QueueHandle_t queue) override { vQueueDelete(queue); }

    QueueResult SendToQueue(QueueHandle_t queue, const void* item,
                            uint32_t timeout) override {
        if (!queue || !item) {
            return QueueResult::kError;
        }

        BaseType_t result = xQueueSend(queue, item, pdMS_TO_TICKS(timeout));

        if (result == pdPASS) {
            return QueueResult::kOk;
        }
        return timeout > 0 ? QueueResult::kTimeout : QueueResult::kFull;
    }

    QueueResult SendToQueueISR(QueueHandle_t queue, const void* item) override {
        if (!queue || !item) {
            return QueueResult::kError;
        }

        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        BaseType_t result =
            xQueueSendFromISR(queue, item, &xHigherPriorityTaskWoken);

        if (xHigherPriorityTaskWoken == pdTRUE) {
            portYIELD_FROM_ISR();
        }

        return (result == pdPASS) ? QueueResult::kOk : QueueResult::kFull;
    }

    QueueResult ReceiveFromQueue(QueueHandle_t queue, void* buffer,
                                 uint32_t timeout) override {
        if (!queue || !buffer) {
            return QueueResult::kError;
        }

        TickType_t xTicksToWait;
        if (timeout == MAX_DELAY) {
            xTicksToWait = portMAX_DELAY;
        } else {
            xTicksToWait = pdMS_TO_TICKS(timeout);
        }

        BaseType_t result = xQueueReceive(queue, buffer, xTicksToWait);
        if (result == pdPASS) {
            return QueueResult::kOk;
        }
        return timeout > 0 ? QueueResult::kTimeout : QueueResult::kEmpty;
    }

    uint32_t getQueueMessagesWaiting(QueueHandle_t queue) override {
        return uxQueueMessagesWaiting(queue);
    }

    void delay(uint32_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms)); }

    uint32_t LightSleep(uint32_t ms) override {
#ifdef ARDUINO_ARCH_ESP32
        const int64_t start_us = esp_timer_get_time();
        esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(ms) * 1000ULL);
        esp_light_sleep_start();
        // esp_timer advances by the time slept, also when another wake-up
        // source ends the sleep before the timer
        const int64_t slept_ms = (esp_timer_get_time() - start_us) / 1000;
        return slept_ms < static_cast<int64_t>(ms)
                   ? static_cast<uint32_t>(slept_ms)
                   : ms;
#else
        delay(ms);
        return ms;
#endif
    }

    /**
     * @brief Milliseconds since boot, continued across deep sleep by
     *        ContinueTickCountFrom()
     */
    uint32_t getTickCount() override {
        return ClockMs() + tick_offset_ms_.load(std::memory_order_relaxed);
    }

#ifdef ARDUINO_ARCH_ESP32
    /**
     * @brief RTC timer time, which runs through deep sleep (not power loss)
     */
    uint64_t GetPersistentTimeUs() override { return esp_rtc_get_time_us(); }

    void DeepSleep(uint32_t ms) override {
        // Let the console finish the last log lines before the power goes
        uart_wait_tx_idle_polling(
            static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM));
        esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(ms) * 1000ULL);
        esp_deep_sleep_start();
    }
#endif

    void ContinueTickCountFrom(uint32_t tick_ms) override {
        tick_offset_ms_.store(tick_ms - ClockMs(), std::memory_order_relaxed);
    }

    void StartScheduler() override { vTaskStartScheduler(); }

    uint32_t getTaskStackWatermark(TaskHandle_t taskHandle) override {
        return StackDepthToBytes(uxTaskGetStackHighWaterMark(taskHandle));
    }

    TaskState getTaskState(TaskHandle_t taskHandle) override {
        eTaskState state = eTaskGetState(taskHandle);
        switch (state) {
            case eRunning:
                return TaskState::kRunning;
            case eReady:
                return TaskState::kReady;
            case eBlocked:
                return TaskState::kBlocked;
            case eSuspended:
                return TaskState::kSuspended;
            case eDeleted:
                return TaskState::kDeleted;
            default:
                return TaskState::kUnknown;
        }
    }

    std::vector<TaskStats> getSystemTaskStats() override {
        std::vector<TaskStats> stats;

        // Get current task info
        TaskHandle_t currentTask = xTaskGetCurrentTaskHandle();
        if (currentTask != nullptr) {
            TaskStats taskStats;
            taskStats.name = pcTaskGetName(currentTask);
            taskStats.state = TaskState::kRunning;
            taskStats.stackWatermark = getTaskStackWatermark(currentTask);
            taskStats.runtime = 0;
            stats.push_back(taskStats);
        }

        return stats;
    }

    void* RegisterISR(void (*callback)(), uint8_t pin, int mode) override {
        attachInterrupt(digitalPinToInterrupt(pin), callback, mode);
        return (void*)callback;
    }

    void NotifyTaskFromISR(TaskHandle_t task_handle) override {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;

        xHigherPriorityTaskWoken =
            xTaskNotifyFromISR(task_handle, 0, eSetValueWithoutOverwrite,
                               &xHigherPriorityTaskWoken);

        if (xHigherPriorityTaskWoken == pdTRUE)
            portYIELD_FROM_ISR();
    }

    QueueResult NotifyTask(TaskHandle_t task_handle, uint32_t value) override {
        BaseType_t response =
            xTaskNotify(task_handle, value, eSetValueWithOverwrite);

        if (response == pdPASS) {
            return QueueResult::kOk;
        } else {
            return QueueResult::kError;
        }
    }

    QueueResult WaitForNotify(uint32_t timeout) override {
        // The timeout is in milliseconds, the RTOS waits in ticks
        const TickType_t ticks_to_wait =
            timeout == MAX_DELAY ? portMAX_DELAY
                                 : static_cast<TickType_t>(MsToTicksRoundedUp(
                                       timeout, configTICK_RATE_HZ));

        // Wait for notification from ISR
        BaseType_t response =
            xTaskNotifyWait(pdTRUE, pdFALSE, NULL, ticks_to_wait);
        if (response == pdPASS) {
            return QueueResult::kOk;
        } else {
            return QueueResult::kTimeout;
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
        return xSemaphoreCreateBinary();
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
        if (initialCount > maxCount) {
            initialCount = maxCount;
        }

        // Create a queue with length maxCount and item size 1 (we just need a token)
        return xSemaphoreCreateCounting(maxCount, initialCount);
    }

    /**
     * @brief Deletes a semaphore
     * @param semaphore Handle to the semaphore to delete
     */
    void DeleteSemaphore(SemaphoreHandle_t semaphore) override {
        vSemaphoreDelete(semaphore);
    }

    /**
     * @brief Takes (acquires) a semaphore
     * 
     * Taking a semaphore is equivalent to receiving an item from the queue.
     * 
     * @param semaphore Handle to the semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    bool TakeSemaphore(SemaphoreHandle_t semaphore, uint32_t timeout) override {
        TickType_t xTicksToWait;
        if (timeout == MAX_DELAY) {
            xTicksToWait = portMAX_DELAY;
        } else {
            xTicksToWait = pdMS_TO_TICKS(timeout);
        }

        BaseType_t result = xSemaphoreTake(semaphore, xTicksToWait);
        return result == pdPASS;
    }

    /**
     * @brief Gives (releases) a semaphore
     * 
     * Giving a semaphore is equivalent to sending an item to the queue.
     * 
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSemaphore(SemaphoreHandle_t semaphore) override {
        return xSemaphoreGive(semaphore) == pdPASS;
    }

    /**
     * @brief Gives (releases) a semaphore from an ISR context
     * @param semaphore Handle to the semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSemaphoreFromISR(SemaphoreHandle_t semaphore) override {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        BaseType_t result =
            xSemaphoreGiveFromISR(semaphore, &xHigherPriorityTaskWoken);

        if (xHigherPriorityTaskWoken == pdTRUE) {
            portYIELD_FROM_ISR();
        }

        return result == pdPASS;
    }

    /**
     * @brief Creates a system-level lock as a FreeRTOS mutex
     *
     * The mutex has priority inheritance: while a low-priority task holds it,
     * that task runs at the priority of the highest task waiting for it. It
     * is created available, and the task that takes it must be the one that
     * gives it back. It must not be used from an interrupt handler.
     *
     * @return Handle to the created system semaphore
     */
    SemaphoreHandle_t CreateSystemSemaphore() override {
        return xSemaphoreCreateMutex();
    }

    /**
     * @brief Takes a system semaphore
     *
     * @param semaphore Handle to the system semaphore
     * @param timeout Maximum time to wait in milliseconds
     * @return true if semaphore was acquired, false on timeout
     */
    bool TakeSystemSemaphore(SemaphoreHandle_t semaphore,
                             uint32_t timeout) override {
        return TakeSemaphore(semaphore, timeout);
    }

    /**
     * @brief Gives a system semaphore
     *
     * Called by the task that took it.
     *
     * @param semaphore Handle to the system semaphore
     * @return true if successful, false otherwise
     */
    bool GiveSystemSemaphore(SemaphoreHandle_t semaphore) override {
        return GiveSemaphore(semaphore);
    }

    /**
     * @brief Deletes a system semaphore
     *
     * @param semaphore Handle to the system semaphore to delete
     */
    void DeleteSystemSemaphore(SemaphoreHandle_t semaphore) override {
        DeleteSemaphore(semaphore);
    }

    /**
     * @brief Check if current task should pause or exit
     *
     * In FreeRTOS, this only checks for task deletion requests.
     * In the native mock, this handles pause/resume functionality.
     *
     * @return true if task should stop, false to continue
     */
    bool ShouldStopOrPause() override {
        // In FreeRTOS, we can't easily check for deletion requests
        // so we just return false to continue execution
        return false;
    }

    /**
     * @brief Cross-platform thread/task yield function
     * 
     * Allows a task to yield execution to other tasks of equal priority.
     */
    inline void YieldTask() override { taskYIELD(); }

    uint32_t GetRandom() override { return esp_random(); }

    /**
     * @brief Set the node address for the current task
     * @param address The node address (e.g., "0x1001")
     */
    void SetCurrentTaskNodeAddress(const char* address) override {
        snprintf(current_node_address_, sizeof(current_node_address_), "%s",
                 address);
    }

    /**
     * @brief Get the node address for the current task
     * @return The node address, or "" if not set
     */
    const char* GetCurrentTaskNodeAddress() const override {
        return current_node_address_;
    }

#ifdef ARDUINO_ARCH_ESP32
    bool WatchdogSubscribe(TaskHandle_t task = nullptr) override {
        if (!task) {
            task = xTaskGetCurrentTaskHandle();
        }
        bool known = false;
        bool add = false;
        portENTER_CRITICAL(&watchdog_lock_);
        TaskHandle_t* entry = FindWatchedTask(task);
        if (entry) {
            known = true;
        } else if ((entry = FindWatchedTask(nullptr)) != nullptr) {
            *entry = task;
            known = true;
            add = !watchdog_paused_;
        }
        portEXIT_CRITICAL(&watchdog_lock_);
        if (!known) {
            return false;
        }
        if (!add) {
            return true;
        }
        // ESP_ERR_INVALID_ARG: the application subscribed this task itself
        const esp_err_t err = esp_task_wdt_add(task);
        bool remove = false;
        portENTER_CRITICAL(&watchdog_lock_);
        entry = FindWatchedTask(task);
        if (err != ESP_OK && err != ESP_ERR_INVALID_ARG) {
            if (entry) {
                *entry = nullptr;
            }
        } else if (watchdog_paused_ || !entry) {
            // Paused or unsubscribed while this call was adding the task
            remove = true;
        }
        portEXIT_CRITICAL(&watchdog_lock_);
        if (remove) {
            esp_task_wdt_delete(task);
        }
        return err == ESP_OK || err == ESP_ERR_INVALID_ARG;
    }

    void WatchdogUnsubscribe(TaskHandle_t task = nullptr) override {
        if (!task) {
            task = xTaskGetCurrentTaskHandle();
        }
        bool remove = false;
        portENTER_CRITICAL(&watchdog_lock_);
        if (TaskHandle_t* entry = FindWatchedTask(task)) {
            *entry = nullptr;
            remove = !watchdog_paused_;
        }
        portEXIT_CRITICAL(&watchdog_lock_);
        if (remove) {
            esp_task_wdt_delete(task);
        }
    }

    void WatchdogFeed() override { esp_task_wdt_reset(); }

    void WatchdogPauseAll() override { SetWatchdogPaused(true); }

    void WatchdogResumeAll() override { SetWatchdogPaused(false); }

    uint32_t GetWatchdogTimeoutMs() override {
#if defined(CONFIG_ESP_TASK_WDT_TIMEOUT_S) && \
    (defined(CONFIG_ESP_TASK_WDT_EN) || defined(CONFIG_ESP_TASK_WDT))
        return static_cast<uint32_t>(CONFIG_ESP_TASK_WDT_TIMEOUT_S) * 1000U;
#else
        return 0;
#endif
    }
#endif  // ARDUINO_ARCH_ESP32

   private:
#ifdef ARDUINO_ARCH_ESP32
    /// Library tasks that can be under the task watchdog at the same time
    static constexpr size_t kMaxWatchedTasks = 8;

    /**
     * @brief Entry of a task in the watched list; nullptr finds a free entry
     *
     * Called with watchdog_lock_ held.
     */
    TaskHandle_t* FindWatchedTask(TaskHandle_t task) {
        for (TaskHandle_t& entry : watched_tasks_) {
            if (entry == task) {
                return &entry;
            }
        }
        return nullptr;
    }

    /**
     * @brief Take every listed task out of the task watchdog, or put every
     * listed task back
     */
    void SetWatchdogPaused(bool paused) {
        TaskHandle_t tasks[kMaxWatchedTasks];
        portENTER_CRITICAL(&watchdog_lock_);
        const bool changed = watchdog_paused_ != paused;
        watchdog_paused_ = paused;
        for (size_t i = 0; i < kMaxWatchedTasks; ++i) {
            tasks[i] = changed ? watched_tasks_[i] : nullptr;
        }
        portEXIT_CRITICAL(&watchdog_lock_);
        for (TaskHandle_t task : tasks) {
            if (!task) {
                continue;
            }
            if (paused) {
                esp_task_wdt_delete(task);
            } else {
                esp_task_wdt_add(task);
            }
        }
    }

    portMUX_TYPE watchdog_lock_ = portMUX_INITIALIZER_UNLOCKED;
    TaskHandle_t watched_tasks_[kMaxWatchedTasks] = {};
    bool watchdog_paused_ = false;
#endif  // ARDUINO_ARCH_ESP32

    /**
     * @brief Milliseconds since boot from a clock that runs during light sleep
     *
     * On ESP32 this is esp_timer time; the FreeRTOS tick count stands still
     * while the MCU light-sleeps.
     */
    static uint32_t ClockMs() {
#ifdef ARDUINO_ARCH_ESP32
        return static_cast<uint32_t>(esp_timer_get_time() / 1000);
#else
        return xTaskGetTickCount() * portTICK_PERIOD_MS;
#endif
    }

    char current_node_address_[8] = {};
    /// Added to ClockMs() so the tick count continues across deep sleep
    std::atomic<uint32_t> tick_offset_ms_{0};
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

#endif  // LORAMESHER_BUILD_ARDUINO