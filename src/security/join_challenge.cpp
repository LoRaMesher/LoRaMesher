/**
 * @file join_challenge.cpp
 * @brief Join challenges and the sponsor table
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/join_challenge.hpp"

namespace loramesher {
namespace security {

bool JoinChallenge::Prepare(SecurityRecord& record, ISecurityStore& store,
                            bool renew) {
    if (Ready() && !renew) {
        return true;
    }
    if ((record.boot_number & kLastBootNumber) == kLastBootNumber) {
        // The next number would repeat the first one
        exhausted_ = true;
        return false;
    }
    SecurityRecord updated = record;
    updated.boot_number = record.boot_number + 1;
    if (!store.Store(updated)) {
        return false;
    }
    record = updated;
    boot_ = updated.boot_number & 0x00FFFFFFu;
    next_sequence_ = 0;
    boot_written_ = true;
    return true;
}

std::optional<uint32_t> JoinChallenge::Next(SecurityRecord& record,
                                            ISecurityStore& store) {
    if (!Prepare(record, store)) {
        return std::nullopt;
    }
    const uint32_t challenge =
        boot_ | (static_cast<uint32_t>(next_sequence_) << 24);
    ++next_sequence_;
    return challenge;
}

void SponsorTable::Remember(AddressType joiner, const Request& request,
                            uint64_t expiry, uint32_t now) {
    Entry* target = nullptr;
    for (auto& entry : entries_) {
        if (entry.used && entry.joiner == joiner) {
            target = &entry;
            break;
        }
    }
    if (!target) {
        for (auto& entry : entries_) {
            if (!entry.used) {
                target = &entry;
                break;
            }
        }
    }
    if (!target) {
        // An entry whose time is over goes first
        for (auto& entry : entries_) {
            if (entry.expiry < now) {
                target = &entry;
                break;
            }
        }
    }
    if (!target) {
        target = &entries_[0];
        for (auto& entry : entries_) {
            if (entry.order < target->order) {
                target = &entry;
            }
        }
    }
    target->used = true;
    target->joiner = joiner;
    target->request = request;
    target->expiry = expiry;
    target->order = next_order_++;
}

std::optional<SponsorTable::Request> SponsorTable::Find(AddressType joiner,
                                                        uint32_t now) const {
    for (const auto& entry : entries_) {
        if (entry.used && entry.joiner == joiner && now <= entry.expiry) {
            return entry.request;
        }
    }
    return std::nullopt;
}

void SponsorTable::Clear() {
    entries_ = {};
    next_order_ = 0;
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
