// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      a minimal unit-test registry and assertion macros
// not:       the driver/regression runner; this only covers C++ modules
// pass:      tests
// concept:   unit testing

#pragma once

#include <cstddef>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace muctest {

struct Test {
  std::string suite;
  std::string name;
  void (*fn)();
};

inline std::vector<Test>& registry() {
  static std::vector<Test> tests;
  return tests;
}

struct Registrar {
  Registrar(const char* suite, const char* name, void (*fn)()) {
    registry().push_back({suite, name, fn});
  }
};

class Failure : public std::exception {
 public:
  explicit Failure(std::string message) : message_(std::move(message)) {}
  [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }

 private:
  std::string message_;
};

template <class T>
concept Streamable = requires(std::ostream& stream, const T& value) { stream << value; };

template <class T>
std::string describe(const T& value) {
  if constexpr (Streamable<T>) {
    std::ostringstream stream;
    stream << value;
    return stream.str();
  } else {
    return "<unprintable>";
  }
}

inline void check(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    throw Failure(std::string(file) + ":" + std::to_string(line) + ": CHECK(" + expression + ")");
  }
}

template <class A, class B>
void check_eq(const A& actual, const B& expected, const char* actual_expression,
              const char* expected_expression, const char* file, int line) {
  if (!(actual == expected)) {
    throw Failure(std::string(file) + ":" + std::to_string(line) + ": CHECK_EQ(" +
                  actual_expression + ", " + expected_expression +
                  ") -> actual=" + describe(actual) + " expected=" + describe(expected));
  }
}

inline int run_all() {
  // CTest redirects stdout to a file. If a test crashes, block-buffered output is lost and
  // the failing case cannot be identified; keep the stream unbuffered so the last printed
  // label survives a segfault.
  std::cout << std::unitbuf;
  std::size_t failed = 0;
  for (const Test& test : registry()) {
    const std::string label = test.suite + "." + test.name;
    try {
      test.fn();
      std::cout << "[  OK  ] " << label << '\n';
    } catch (const Failure& failure) {
      ++failed;
      std::cout << "[ FAIL ] " << label << "\n         " << failure.what() << '\n';
    } catch (const std::exception& error) {
      ++failed;
      std::cout << "[ FAIL ] " << label << "\n         unexpected exception: " << error.what()
                << '\n';
    } catch (...) {
      ++failed;
      std::cout << "[ FAIL ] " << label << "\n         unexpected exception\n";
    }
  }
  std::cout << '\n'
            << registry().size() << " tests, " << (registry().size() - failed) << " passed, "
            << failed << " failed\n";
  return failed == 0 ? 0 : 1;
}

}  // namespace muctest

#define MU_TEST(suite, name)                                            \
  static void suite##_##name();                                         \
  static const ::muctest::Registrar suite##_##name##_registrar(         \
      #suite, #name, &suite##_##name);                                  \
  static void suite##_##name()

#define CHECK(condition) ::muctest::check((condition), #condition, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected) \
  ::muctest::check_eq((actual), (expected), #actual, #expected, __FILE__, __LINE__)
