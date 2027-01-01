// src/types/radio/radio_state.hpp
#pragma once

namespace loramesher {
namespace radio {

/**
 * @brief Enumeration of possible radio states
 * 
 * Defines the various operational states that a radio module can be in.
 */
enum class RadioState {
    kIdle,      ///< Radio is idle, not transmitting or receiving
    kReceive,   ///< Radio is in receive mode
    kTransmit,  ///< Radio is transmitting
    kCad,       ///< Radio is performing Channel Activity Detection
    kSleep,     ///< Radio is in sleep mode
    kError      ///< Radio is in an error state
};

/**
 * @brief What a radio in receive mode reports about the channel
 *
 * The first value is the answer of a radio that cannot tell.
 */
enum class ReceiveActivity : unsigned char {
    kUnsupported = 0,  ///< The radio cannot report whether a frame is arriving
    kIdle,             ///< No frame is arriving
    kFrame             ///< A preamble or a frame is being received
};

}  // namespace radio
}  // namespace loramesher