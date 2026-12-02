#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace mm::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

struct Registrar {
    Registrar(std::string name, std::function<void()> fn) {
        registry().push_back(TestCase{std::move(name), std::move(fn)});
    }
};

inline void fail(const char* expr, const char* file, int line) {
    std::ostringstream oss;
    oss << file << ":" << line << ": assertion failed: " << expr;
    throw std::runtime_error(oss.str());
}

}  // namespace mm::test

#define MM_TEST(name)                                                       \
    static void mm_test_fn_##name();                                        \
    static ::mm::test::Registrar mm_test_reg_##name(#name, mm_test_fn_##name); \
    static void mm_test_fn_##name()

#define MM_CHECK(cond)                                    \
    do {                                                  \
        if (!(cond)) {                                    \
            ::mm::test::fail(#cond, __FILE__, __LINE__);  \
        }                                                 \
    } while (0)
