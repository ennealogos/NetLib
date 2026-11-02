#pragma once

#include <cstdint>

// 定时器句柄：由 EventLoop::runAfter / runEvery 返回。
// 默认构造的 TimerId 无效（value == 0），可以安全地传给 cancelTimer。
class TimerId {
public:
    TimerId() = default;
    explicit TimerId(uint64_t value) : value_(value) {}

    uint64_t value() const { return value_; }
    bool valid() const { return value_ != 0; }

private:
    uint64_t value_ = 0;
};
