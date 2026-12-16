#include "test_framework.hpp"

#include <algorithm>
#include <iostream>
#include <string>

namespace ptest {

int runAll(int argc, char** argv) {
    std::string filter;
    if (argc > 1) filter = argv[1];

    auto& all = registry();
    std::stable_sort(all.begin(), all.end(), [](const TestCase& a, const TestCase& b) {
        if (a.suite != b.suite) return a.suite < b.suite;
        return a.name < b.name;
    });

    int passed = 0;
    int failed = 0;
    std::vector<std::string> failures;

    for (const auto& test : all) {
        const std::string full = test.suite + "." + test.name;
        if (!filter.empty() && full.find(filter) == std::string::npos) continue;
        try {
            test.fn();
            ++passed;
        } catch (const Failure& f) {
            ++failed;
            failures.push_back(full + "\n" + f.message);
        } catch (const std::exception& e) {
            ++failed;
            failures.push_back(full + "\n  unexpected exception: " + e.what());
        } catch (...) {
            ++failed;
            failures.push_back(full + "\n  unknown exception");
        }
    }

    for (const auto& f : failures) std::cerr << "FAIL " << f << "\n\n";
    std::cout << passed << " passed, " << failed << " failed, " << assertionCount()
              << " assertions\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace ptest

int main(int argc, char** argv) { return ptest::runAll(argc, argv); }
