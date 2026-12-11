/**
 * Feature Test Runner
 *
 * Runs all CSS/DOM feature tests and generates screenshots + HTML report.
 *
 * Usage:
 *   ./run_feature_tests [output_dir]
 *
 * Default output: zig-out/tmp/features/
 */

#include "feature_test_framework.hpp"

#include <cstdio>
#include <string>

int main(int argc, char* argv[]) {
    std::printf("=== Dong Feature Test Runner ===\n");

    std::string output_dir = "zig-out/tmp/features";
    if (argc > 1) {
        output_dir = argv[1];
    }

    std::printf("Output directory: %s\n", output_dir.c_str());

    dong::test::FeatureTestRunner runner;
    runner.addTests(dong::test::tests::getAllTests());

    auto results = runner.runAll(output_dir);

    std::string report_path = output_dir + "/report.html";
    runner.generateReport(results, report_path);
    std::printf("\nReport generated: %s\n", report_path.c_str());

    int failed = 0;
    for (const auto& r : results) {
        if (!r.passed) ++failed;
    }

    return (results.empty() || failed > 0) ? 1 : 0;
}
