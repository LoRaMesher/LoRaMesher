/**
 * @file manager_rank.hpp
 * @brief Order of two managers of one network
 *
 * A network that splits in two halves elects a manager in the half that
 * lost the first one. When the halves hear each other again both managers
 * announce the same network id. Every node that hears both applies the
 * order below to the fields of the two sync beacons, so every node names
 * the same manager as the one that stays.
 */

#pragma once

#include <cstdint>

#include "types/messages/base_header.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief What a sync beacon says about the manager it comes from
 */
struct ManagerRank {
    AddressType address = 0;  ///< Address of the manager
    uint8_t priority = 0xFF;  ///< Election priority, lower wins
    uint8_t term = 0;         ///< Manager term, 0 when the build counts none
    uint8_t node_count = 1;   ///< Nodes of the manager's half, itself included
};

/**
 * @brief Whether the newer of two manager terms is @p term
 *
 * Terms wrap at 256. A term is newer when it is at most 127 steps ahead.
 */
inline bool IsNewerManagerTerm(uint8_t term, uint8_t than) {
    return term != than && static_cast<uint8_t>(term - than) < 128;
}

/**
 * @brief Whether @p other is the manager that stays, seen from @p own
 *
 * The steps, in order. The first one that applies decides:
 *  1. The two halves together hold more nodes than @p max_network_nodes:
 *     nobody moves, since the manager that stays could not take them all.
 *  2. A manager alone yields to a manager with members.
 *  3. When both beacons carry a term, the newer term stays.
 *  4. The lower election priority stays, and at equal priority the lower
 *     address.
 *
 * Each step gives opposite answers with the two managers swapped, or the
 * same answer "nobody moves", so the two halves never both move.
 *
 * @param other Manager announced by the beacon just heard
 * @param own Manager this node follows, or this node when it is one
 * @param max_network_nodes Configured size limit of the network
 * @return true when the nodes that follow @p own move to @p other
 */
inline bool OutranksAsManager(const ManagerRank& other, const ManagerRank& own,
                              uint8_t max_network_nodes) {
    if (other.address == own.address) {
        return false;
    }
    const uint16_t together = static_cast<uint16_t>(other.node_count) +
                              static_cast<uint16_t>(own.node_count);
    if (together > max_network_nodes) {
        return false;
    }
    const bool other_alone = other.node_count <= 1;
    const bool own_alone = own.node_count <= 1;
    if (other_alone != own_alone) {
        return own_alone;
    }
    if (other.term != 0 && own.term != 0 && other.term != own.term) {
        return IsNewerManagerTerm(other.term, own.term);
    }
    if (other.priority != own.priority) {
        return other.priority < own.priority;
    }
    return other.address < own.address;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
