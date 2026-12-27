/**
 * @file task_progress.hpp
 * @brief Progress counter and task watchdog subscription of one library task
 */
#pragma once

#include <atomic>
#include <cstdint>

#include "os/os_port.hpp"

namespace loramesher {
namespace os {

/**
 * @brief Counts the loop passes of a long-lived task and keeps the task under
 * the platform's task watchdog while that is wanted
 *
 * The task calls LoopPass() once per pass of its own loop. That call is the
 * only place where the watchdog is fed, so a feed always means that the loop
 * came round. Before a block that is legitimately longer than the watchdog
 * timeout (parking, leaving the loop) the task calls Leave().
 *
 * An owner that freezes the task from outside (SuspendTask) calls
 * BeginHold(), suspends the task, then calls HoldSuspended(); it calls
 * EndHold() before it resumes the task. All state is atomic and no lock is
 * taken, so a task frozen in the middle of LoopPass() never blocks its owner.
 */
class TaskProgress {
   public:
    /**
     * @brief Ask for the task to be watched, or not
     *
     * Takes effect at the task's next loop pass.
     */
    void SetWatchdogEnabled(bool enabled) { enabled_.store(enabled); }

    /**
     * @brief Whether the task is asked to be watched
     */
    bool IsWatchdogEnabled() const { return enabled_.load(); }

    /**
     * @brief Loop passes counted so far; wraps at 2^32
     */
    uint32_t GetLoopCount() const { return loop_count_.load(); }

    /**
     * @brief Whether the task was under the watchdog at its last loop pass
     */
    bool IsWatched() const { return watched_.load(); }

    // Task side

    /**
     * @brief Count one loop pass and feed the watchdog
     *
     * Subscribes the calling task when watching is enabled and no hold is in
     * effect, and unsubscribes it otherwise.
     */
    void LoopPass() {
        loop_count_.fetch_add(1);
        auto& rtos = GetRTOS();
        if (enabled_.load() && !held_.load()) {
            const bool watched = rtos.WatchdogSubscribe();
            watched_.store(watched);
            if (watched) {
                rtos.WatchdogFeed();
            }
        } else if (watched_.exchange(false)) {
            rtos.WatchdogUnsubscribe();
        }
    }

    /**
     * @brief Take the calling task out of the watchdog before a long block
     *
     * The next LoopPass() subscribes it again.
     */
    void Leave() {
        if (watched_.exchange(false)) {
            GetRTOS().WatchdogUnsubscribe();
        }
    }

    // Owner side

    /**
     * @brief Announce that the owner is about to suspend the task
     */
    void BeginHold() { held_.store(true); }

    /**
     * @brief Take the suspended task out of the watchdog
     *
     * Called after SuspendTask(): the task no longer runs, so it cannot
     * subscribe again behind this call.
     *
     * @param task Handle of the suspended task
     */
    void HoldSuspended(TaskHandle_t task) {
        if (enabled_.load() || watched_.load()) {
            GetRTOS().WatchdogUnsubscribe(task);
        }
        watched_.store(false);
    }

    /**
     * @brief End the hold; called before ResumeTask()
     */
    void EndHold() { held_.store(false); }

   private:
    std::atomic<bool> enabled_{false};
    std::atomic<bool> held_{false};
    std::atomic<bool> watched_{false};
    std::atomic<uint32_t> loop_count_{0};
};

}  // namespace os
}  // namespace loramesher
