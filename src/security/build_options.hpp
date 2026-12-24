/**
 * @file build_options.hpp
 * @brief Compile-time switch of the authenticated mode
 */

#pragma once

/**
 * @brief Whether the authenticated mode is part of the build
 *
 * 0 (default): the sources of the mode compile to nothing. A node that is
 * configured for the mode refuses to start with kSecurityNotBuilt.
 * 1: the mode is built and is selected at run time with a network key.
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
