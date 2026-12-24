#pragma once

// Minimal std-only Result<T> (spec v2.0 §6.2: parse_params / validate /
// compile return Result<...>). Errors are values (ok flag + message string);
// exceptions are not an error channel.
//
// - Result<T> stores a value on success or an error string on failure.
// - Move-only payloads (e.g. Result<std::unique_ptr<T>>) are supported: the
//   Result is move-only exactly when T is move-only (std::optional<T> storage).
// - Result<void> is the specialization for "no payload".
// - value() has the precondition ok(); misuse is a programmer error and
//   throws std::bad_optional_access (via std::optional::value()), not an
//   error channel.

#include <optional>
#include <string>
#include <utility>

namespace riftfall::sgm::core {

template <typename T>
class Result {
public:
    static Result success(T value) {
        Result r;
        r.ok_ = true;
        r.value_.emplace(std::move(value));
        return r;
    }

    static Result failure(std::string message) {
        Result r;
        r.ok_ = false;
        r.error_ = std::move(message);
        return r;
    }

    bool ok() const noexcept { return ok_; }
    explicit operator bool() const noexcept { return ok_; }

    const std::string& error() const noexcept { return error_; }

    // Precondition: ok(). Violating it is a programmer error and throws
    // std::bad_optional_access via std::optional::value().
    T& value() & { return value_.value(); }
    const T& value() const& { return value_.value(); }
    T&& value() && { return std::move(value_).value(); }

private:
    Result() = default;

    bool ok_ = false;
    std::optional<T> value_;
    std::string error_;
};

template <>
class Result<void> {
public:
    static Result success() { return Result(true, std::string{}); }

    static Result failure(std::string message) {
        return Result(false, std::move(message));
    }

    bool ok() const noexcept { return ok_; }
    explicit operator bool() const noexcept { return ok_; }

    const std::string& error() const noexcept { return error_; }

private:
    Result(bool ok, std::string error) : ok_(ok), error_(std::move(error)) {}

    bool ok_ = false;
    std::string error_;
};

} // namespace riftfall::sgm::core
