#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace test {

struct Failure : std::runtime_error {
  explicit Failure(const std::string& message) : std::runtime_error(message) {}
};

using TestFunction = void (*)();

void Register(const char* name, TestFunction function);
int RunAll(int argc, wchar_t** argv);

const std::filesystem::path& SourceDir();
const std::filesystem::path& BuildDir();
const std::filesystem::path& BinDir();
const std::filesystem::path& WorkDir();

void Check(bool condition, const char* expression, const char* file, int line);
void CheckEqualStrings(const std::string& actual, const std::string& expected,
                       const char* expression, const char* file, int line);

template <typename A, typename B>
void CheckEqual(const A& actual, const B& expected, const char* expression, const char* file,
                int line) {
  if (!(actual == expected)) {
    std::ostringstream stream;
    stream << expression << " at " << file << ":" << line << " (actual " << actual
           << ", expected " << expected << ")";
    throw Failure(stream.str());
  }
}

template <typename A, typename B>
void CheckNear(const A& actual, const B& expected, double tolerance, const char* expression,
               const char* file, int line) {
  const double difference = static_cast<double>(actual) - static_cast<double>(expected);
  if (difference > tolerance || difference < -tolerance) {
    std::ostringstream stream;
    stream << expression << " at " << file << ":" << line << " (actual " << actual
           << ", expected " << expected << " +/- " << tolerance << ")";
    throw Failure(stream.str());
  }
}

struct Registrar {
  Registrar(const char* name, TestFunction function) { Register(name, function); }
};

}  // namespace test

#define TEST_CASE(name)                                                   \
  static void name();                                                     \
  static ::test::Registrar test_registrar_##name(#name, &name);          \
  static void name()

#define CHECK(expression) \
  ::test::Check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)

#define CHECK_EQ(actual, expected) \
  ::test::CheckEqual((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)

#define CHECK_NEAR(actual, expected, tolerance) \
  ::test::CheckNear((actual), (expected), (tolerance), #actual " ~= " #expected, __FILE__, __LINE__)

#define CHECK_THROWS(statement)                                                  \
  do {                                                                           \
    bool threw = false;                                                          \
    try {                                                                        \
      statement;                                                                 \
    } catch (...) {                                                              \
      threw = true;                                                              \
    }                                                                            \
    ::test::Check(threw, "expected an exception: " #statement, __FILE__, __LINE__); \
  } while (false)
