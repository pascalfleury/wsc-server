#ifndef WSC_SERVER_LIBWSC_SERVER_VALUE_H_
#define WSC_SERVER_LIBWSC_SERVER_VALUE_H_

namespace wsc_server {

// A value that may change while the server runs, such as a setting (D-48).
template <typename T>
class Value {
 public:
  virtual ~Value() = default;
  [[nodiscard]] virtual T Get() const = 0;  // thread-safe
};

// What a component holds of a setting: a fixed value, or a Value, which must
// outlive it. Read it at each use; do not keep a copy.
template <typename T>
class Live {
 public:
  Live(T fixed) : fixed_(fixed) {}                 // NOLINT(*-explicit-*)
  Live(const Value<T>& value) : value_(&value) {}  // NOLINT(*-explicit-*)

  [[nodiscard]] T Get() const {
    return value_ != nullptr ? value_->Get() : fixed_;
  }

 private:
  T fixed_{};
  const Value<T>* value_ = nullptr;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_VALUE_H_
