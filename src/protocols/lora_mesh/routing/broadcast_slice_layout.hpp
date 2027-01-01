/**
 * @file broadcast_slice_layout.hpp
 * @brief How the places of one routing table frame are shared
 */

#pragma once

#include <algorithm>
#include <cstddef>

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Places of one routing table frame taken by entries with a capability
 *
 * Entries of nodes with a capability (a gateway) take at most half of the
 * frame, and at least one place. Places the other entries cannot fill go to
 * them as well. A frame of one entry is not shared: the caller sends both
 * kinds in one rotation.
 *
 * @param with_capability Entries to advertise that carry a capability
 * @param without Entries to advertise that carry none
 * @param max_entries Entries one frame holds
 * @return size_t Places for entries with a capability
 */
inline size_t CapabilityPlacesPerSlice(size_t with_capability, size_t without,
                                       size_t max_entries) {
    if (without == 0) {
        return std::min(with_capability, max_entries);
    }
    const size_t half = std::max<size_t>(1, max_entries / 2);
    const size_t left_free = max_entries > without ? max_entries - without : 0;
    return std::min({with_capability, std::max(half, left_free), max_entries});
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
