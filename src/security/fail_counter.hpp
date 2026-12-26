/**
 * @file fail_counter.hpp
 * @brief Count of failed tag checks under one key
 */

#pragma once

#include <cstdint>
#include <optional>

#include "security/security_events.hpp"
#include "security/tag_context.hpp"

namespace loramesher {
namespace security {

/**
 * @brief Counts failed tag checks
 *
 * The count never stops reception or transmission. It saturates at
 * 2^32 - 1. Every 1,024 failures the owner writes it to flash, so a cold
 * boot loses at most 1,023 of them.
 */
class FailCounter {
   public:
    /// What one failure asks the owner to do
    struct Step {
        bool flush = false;                  ///< Write the count to flash now
        std::optional<SecurityEvent> event;  ///< Event to raise, if any
    };

    /// Starts from a stored or resumed count
    void Reset(uint32_t count) { count_ = count; }

    /// Counts one failed tag check
    Step Add() {
        Step step;
        if (count_ == UINT32_MAX) {
            return step;
        }
        ++count_;
        step.flush = (count_ % kFailFlushStep) == 0;
        if (count_ == kFailNotice) {
            step.event = SecurityEvent::kAuthFailuresNotice;
        } else if (count_ == kFailWarning) {
            step.event = SecurityEvent::kAuthFailuresWarning;
        } else if (count_ == kFailKeyChange) {
            step.event = SecurityEvent::kKeyChangeRecommended;
        }
        return step;
    }

    uint32_t count() const { return count_; }

   private:
    uint32_t count_ = 0;
};

}  // namespace security
}  // namespace loramesher
