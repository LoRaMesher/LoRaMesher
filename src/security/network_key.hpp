/**
 * @file network_key.hpp
 * @brief Holder of a network key that erases it when it is no longer needed
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "security/security_events.hpp"

namespace loramesher {
namespace security {

/**
 * @brief Overwrites a key with zeros in a way the compiler keeps
 */
inline void EraseKey(Key128& key) {
    volatile uint8_t* bytes = key.data();
    for (size_t i = 0; i < key.size(); ++i) {
        bytes[i] = 0;
    }
}

/**
 * @brief A network key on its way from the application to the protocol
 *
 * The key is erased when it is taken, when it is cleared and when the
 * holder is destroyed.
 */
class NetworkKeySlot {
   public:
    NetworkKeySlot() = default;
    NetworkKeySlot(const NetworkKeySlot&) = default;
    NetworkKeySlot& operator=(const NetworkKeySlot&) = default;

    ~NetworkKeySlot() { Clear(); }

    /// Stores a key
    void Set(const Key128& key) {
        key_ = key;
        present_ = true;
    }

    /// Whether a key is stored
    bool Has() const { return present_; }

    /**
     * @brief Moves the key out and erases it here
     *
     * @param key Receives the key
     * @return false when no key is stored
     */
    bool Take(Key128& key) {
        if (!present_) {
            return false;
        }
        key = key_;
        Clear();
        return true;
    }

    /// Erases the key
    void Clear() {
        EraseKey(key_);
        present_ = false;
    }

   private:
    Key128 key_{};
    bool present_ = false;
};

}  // namespace security
}  // namespace loramesher
