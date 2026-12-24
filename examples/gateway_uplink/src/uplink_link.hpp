/**
 * @file uplink_link.hpp
 * @brief The second link of the gateway, behind a small interface
 *
 * The gateway forwards what it receives from the mesh to a second link: a
 * satellite modem, a cellular modem, another LoRa radio. LoRaMesher has no
 * driver for any of them. The application owns that radio and reaches it
 * through this interface, so the example builds and runs with the stub
 * below and no extra hardware.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <iostream>

/**
 * @brief What the gateway needs from its second link
 */
class UplinkLink {
   public:
    virtual ~UplinkLink() = default;

    /**
     * @brief Prepare the link
     * @return true if it can be used
     */
    virtual bool Begin() = 0;

    /**
     * @brief Longest time one frame of @p payload_bytes keeps the link busy
     *
     * Everything Send() does counts: waking the modem, the transmission
     * and, if the link waits for one, the acknowledgement. The gateway asks
     * LoRaMesher for a silent window at least this long.
     *
     * @param payload_bytes Size of the frame
     * @return Time in milliseconds
     */
    virtual uint32_t BusyTimeMs(size_t payload_bytes) const = 0;

    /**
     * @brief Send one frame and return when the link is idle again
     *
     * Must return within BusyTimeMs(length).
     *
     * @param data Frame to send
     * @param length Size of the frame
     * @return true if the frame was handed to the link
     */
    virtual bool Send(const uint8_t* data, size_t length) = 0;
};

/**
 * @brief Stand-in for a real second link: prints each frame
 *
 * Models a slow link with a fixed start-up time and a time per byte, which
 * is what decides how long a window the gateway needs. It does not block
 * for that time: replace it with a driver that does the real work.
 */
class PrintingUplinkLink : public UplinkLink {
   public:
    /**
     * @param startup_ms Time the modelled link needs before the first byte
     * @param ms_per_byte Time the modelled link needs per payload byte
     */
    PrintingUplinkLink(uint32_t startup_ms, uint32_t ms_per_byte)
        : startup_ms_(startup_ms), ms_per_byte_(ms_per_byte) {}

    bool Begin() override {
        std::cout << "Uplink: printing stub, no second radio" << std::endl;
        return true;
    }

    uint32_t BusyTimeMs(size_t payload_bytes) const override {
        return startup_ms_ +
               ms_per_byte_ * static_cast<uint32_t>(payload_bytes);
    }

    bool Send(const uint8_t* data, size_t length) override {
        std::cout << "Uplink: " << length << " bytes:" << std::hex;
        for (size_t i = 0; i < length; ++i) {
            std::cout << " " << static_cast<int>(data[i]);
        }
        std::cout << std::dec << std::endl;
        ++frames_sent_;
        return true;
    }

    /** @brief Number of frames sent so far */
    uint32_t frames_sent() const { return frames_sent_; }

   private:
    uint32_t startup_ms_;
    uint32_t ms_per_byte_;
    uint32_t frames_sent_ = 0;
};
