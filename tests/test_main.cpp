#include <iostream>

#include "test_framework.hpp"

int main() {
    std::size_t passed = 0;
    std::size_t failed = 0;

    for (const auto& tc : mm::test::registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cerr << "[FAIL] " << tc.name << ": " << ex.what() << "\n";
            ++failed;
        } catch (...) {
            std::cerr << "[FAIL] " << tc.name << ": unknown exception\n";
            ++failed;
        }
    }

    std::cout << "\nTotal: " << (passed + failed)
              << ", Passed: " << passed
              << ", Failed: " << failed << "\n";
    return failed == 0 ? 0 : 1;
}
