#pragma once

#include <functional>
#include <type_traits>

namespace vl {

template <typename Signature>
class Func;

template <typename R, typename... Args>
class Func<R(Args...)> {
public:
    Func() = default;

    template <typename F, typename std::enable_if<!std::is_same<typename std::decay<F>::type, Func>::value, int>::type = 0>
    Func(F&& f) : fn_(std::forward<F>(f)) {}

    R operator()(Args... args) const {
        return fn_(args...);
    }

    explicit operator bool() const {
        return static_cast<bool>(fn_);
    }

private:
    std::function<R(Args...)> fn_;
};

} // namespace vl
