/**
 * @file build_options.hpp
 * @brief Compile-time switch of the authenticated mode
 */

#pragma once

/**
 * @brief Whether the authenticated mode is part of the build
 *
 * 1 (default): the mode is built. A node with a network key runs in it, a
 * node without one sends and accepts plain frames.
 * 0: the sources of the mode compile to nothing, and the functions that
 * take a network key do not compile. This saves the flash of the mode in a
 * product that never uses a key.
 *
 * Set it for the whole build, for example with
 * -DLORAMESHER_ENABLE_AUTHENTICATED_MODE=0 in the compiler flags.
 */
#ifndef LORAMESHER_ENABLE_AUTHENTICATED_MODE
#define LORAMESHER_ENABLE_AUTHENTICATED_MODE 1
#endif

namespace loramesher {
namespace security {

/// True in a build that contains the authenticated mode
constexpr bool kAuthenticatedModeBuilt =
    LORAMESHER_ENABLE_AUTHENTICATED_MODE != 0;

}  // namespace security
}  // namespace loramesher
