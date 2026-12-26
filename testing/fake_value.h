#ifndef WSC_SERVER_TESTING_FAKE_VALUE_H_
#define WSC_SERVER_TESTING_FAKE_VALUE_H_

#include <utility>

#include "libwsc_server/value.h"

namespace wsc_server {

// A setting that the test changes while its user runs.
template <typename T>
struct FakeValue final : Value<T> {
  explicit FakeValue(T initial) : value(std::move(initial)) {}
  [[nodiscard]] T Get() const override { return value; }
  T value;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTING_FAKE_VALUE_H_
