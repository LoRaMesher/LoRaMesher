/**
 * @file runner.hpp
 * @brief Runs one lmsim scenario with the real protocol on the fiber RTOS
 */
#pragma once

#include <string>

#include "scenario.hpp"

namespace loramesher {
namespace lmsim {

/**
 * @brief What one run produces
 */
struct RunOutput {
    bool finished = false;  ///< The scenario ran to its end
    std::string result;     ///< One-line JSON result
    std::string node_csv;   ///< Per-node table, CSV with a header line
};

/**
 * @brief Register the scenario as the single GoogleTest test of the process
 *
 * The run reuses the multi-node test fixture (virtual network, virtual time,
 * node creation and reset), which is a GoogleTest fixture; RUN_ALL_TESTS()
 * then executes it and fills @p output.
 *
 * @param scenario Scenario to run; must outlive RUN_ALL_TESTS()
 * @param output Filled when the run ends; must outlive RUN_ALL_TESTS()
 */
void RegisterScenario(const Scenario& scenario, RunOutput* output);

}  // namespace lmsim
}  // namespace loramesher
