/**
 * @file node_capabilities.hpp
 * @brief Node capability definitions for mesh networking
 */

#pragma once

#include <cstdint>

namespace loramesher {

/**
 * @brief Bit flags for node capabilities
 *
 * Capabilities define what a node can do in the mesh network.
 * Multiple capabilities can be combined using bitwise OR.
 */
enum NodeCapabilities : uint8_t {
    NONE = 0x00,     ///< No special capabilities
    GATEWAY = 0x01,  ///< Node has internet connectivity
    /// Node takes part in bulk transfer sessions. Reserved for release
    /// 3.1: no node of this release sets it, and every node carries the
    /// bit of another node through its routing frames unchanged.
    BULK_TRANSFER = 0x02,
    RESERVED = 0x40,  ///< Reserved for future use
};

}  // namespace loramesher
