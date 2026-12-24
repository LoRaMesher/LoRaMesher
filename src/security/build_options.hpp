/**
 * @file build_options.hpp
 * @brief Compile-time switch of the authenticated mode
 */

#pragma once

/**
 * @brief Whether the authenticated mode is part of the build
 *
 * 0 (default): the sources of the mode compile to nothing, and the functions
 * that take a network key do not compile.
 * 1: the mode is built. A node with a network key runs in it.
 *
 * Set it for the whole build, for example with
 * -DLORAMESHER_ENABLE_AUTHENTICATED_MODE=1 in the compiler flags.
 */
#ifndef LORAMESHER_ENABLE_AUTHENTICATED_MODE
#define LORAMESHER_ENABLE_AUTHENTICATED_MODE 0
#endif

namespace loramesher {
namespace security {

/// True in a build that contains the authenticated mode
constexpr bool kAuthenticatedModeBuilt =
    LORAMESHER_ENABLE_AUTHENTICATED_MODE != 0;

}  // namespace security
}  // namespace loramesher
