/**
 * @file main.cpp
 * @brief lmsim: run one mesh scenario in virtual time and print its metrics
 *
 * Usage: lmsim <scenario.json> [--seed N] [--set path=value]... [--csv FILE]
 *              [--out FILE] [--print-scenario]
 *
 * The result is one JSON line on stdout. Exit status: 0 when the run
 * finished, 1 when the simulation failed, 2 for invalid arguments or an
 * invalid scenario.
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "runner.hpp"
#include "scenario.hpp"
#include "utils/logger.hpp"

namespace {

using loramesher::lmsim::json::Error;

constexpr int kExitOk = 0;
constexpr int kExitRunFailed = 1;
constexpr int kExitUsage = 2;

void PrintUsage() {
    std::cerr
        << "Usage: lmsim <scenario.json> [options]\n"
           "  --seed N            Override the scenario seed\n"
           "  --set path=value    Override one scenario value, e.g.\n"
           "                      --set protocol.guard_time_ms=40 "
           "(repeatable)\n"
           "  --csv FILE          Write a per-node CSV table\n"
           "  --out FILE          Also write the result line to FILE\n"
           "  --print-scenario    Print the resolved scenario JSON and exit\n"
           "Logging: LORAMESHER_LOG (level) and LORAMESHER_LOG_FILE (path);\n"
           "without LORAMESHER_LOG_FILE the protocol log is discarded.\n";
}

std::string ReadFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw Error("cannot read " + path);
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

void WriteFile(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    if (!out || !(out << text)) {
        throw Error("cannot write " + path);
    }
}

/// Prints test failures to stderr; GoogleTest's own console output is removed
class FailureReporter : public ::testing::EmptyTestEventListener {
    void OnTestPartResult(const ::testing::TestPartResult& r) override {
        if (r.failed()) {
            std::cerr << "lmsim: " << (r.file_name() ? r.file_name() : "")
                      << ":" << r.line_number() << ": " << r.summary() << "\n";
        }
    }
};

}  // namespace

int main(int argc, char** argv) {
    std::string scenario_path;
    std::string csv_path;
    std::string out_path;
    std::vector<std::string> sets;
    bool print_scenario = false;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "lmsim: " << arg << " needs a value\n";
                std::exit(kExitUsage);
            }
            return argv[++i];
        };
        if (arg == "--seed") {
            sets.push_back("seed=" + value());
        } else if (arg == "--set") {
            sets.push_back(value());
        } else if (arg == "--csv") {
            csv_path = value();
        } else if (arg == "--out") {
            out_path = value();
        } else if (arg == "--print-scenario") {
            print_scenario = true;
        } else if (arg == "-h" || arg == "--help") {
            PrintUsage();
            return kExitOk;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "lmsim: unknown option " << arg << "\n";
            PrintUsage();
            return kExitUsage;
        } else if (scenario_path.empty()) {
            scenario_path = arg;
        } else {
            std::cerr << "lmsim: more than one scenario file\n";
            return kExitUsage;
        }
    }
    if (scenario_path.empty()) {
        PrintUsage();
        return kExitUsage;
    }

    loramesher::lmsim::Scenario scenario;
    try {
        auto root = loramesher::lmsim::json::Parse(ReadFile(scenario_path));
        for (const std::string& s : sets) {
            loramesher::lmsim::ApplyOverride(root, s);
        }
        if (print_scenario) {
            loramesher::lmsim::json::Writer w;
            loramesher::lmsim::json::WriteValue(w, root);
            std::cout << w.str() << "\n";
            return kExitOk;
        }
        scenario = loramesher::lmsim::ParseScenario(root);
    } catch (const Error& e) {
        std::cerr << "lmsim: " << scenario_path << ": " << e.what() << "\n";
        return kExitUsage;
    }
    if (!scenario.connected) {
        std::cerr << "lmsim: warning: the topology graph is not connected\n";
    }

    // The test fixture skips its per-test log file when this is set
    if (std::getenv("LORAMESHER_LOG_FILE") == nullptr) {
        setenv("LORAMESHER_LOG_FILE", "/dev/null", 1);
        loramesher::LOG.SetLogLevel(loramesher::LogLevel::kNone);
    }

    int gtest_argc = 1;
    ::testing::InitGoogleTest(&gtest_argc, argv);
    auto& listeners = ::testing::UnitTest::GetInstance()->listeners();
    delete listeners.Release(listeners.default_result_printer());
    listeners.Append(new FailureReporter);

    loramesher::lmsim::RunOutput output;
    loramesher::lmsim::RegisterScenario(scenario, &output);

    auto wall_start = std::chrono::steady_clock::now();
    int status = RUN_ALL_TESTS();
    double wall_s = std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - wall_start)
                        .count();

    if (!output.finished) {
        std::cerr << "lmsim: the simulation did not finish\n";
        return kExitRunFailed;
    }
    std::cout << output.result << "\n" << std::flush;
    try {
        if (!out_path.empty()) {
            WriteFile(out_path, output.result + "\n");
        }
        if (!csv_path.empty()) {
            WriteFile(csv_path, output.node_csv);
        }
    } catch (const Error& e) {
        std::cerr << "lmsim: " << e.what() << "\n";
        return kExitRunFailed;
    }
    std::fprintf(stderr, "lmsim: %s seed %u finished in %.2f s wall\n",
                 scenario.name.c_str(), scenario.seed, wall_s);
    return status == 0 ? kExitOk : kExitRunFailed;
}
