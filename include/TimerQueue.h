#pragma once

#include "noncopyable.h"
#include "TimerId.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

class EventLoop;
class Channel;

// TimerQueue：基于 timerfd 的定时器队列。
//
// 工作方式：
//   1. 用 timerfd_create(CLOCK_MONOTONIC) 创建一个可被 epoll 监听的 fd；
//   2. 所有定时器按“到期时间”存进 std::map，最早到期的排在 begin()；
//   3. 每次增删定时器后，用 timerfd_settime 把 fd 重新装载到最早到期时间；
//   4. timerfd 可读时，取出所有已到期定时器执行回调，再重新装载。
//
// 线程模型：
//   addTimer / cancel 可以在任意线程调用，内部会 runInLoop 投递到 loop 线程；
//   timers_ / activeTimers_ / timerfd_ 只在 loop 线程访问。
//
// 时间基准：
//   使用 std::chrono::steady_clock（Linux 上对应 CLOCK_MONOTONIC），
//   不受系统时间（NTP）调整影响，适合 Raft 心跳/选举超时。
class TimerQueue : noncopyable {
public:
    using TimerCallback = std::function<void()>;
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit TimerQueue(EventLoop* loop);
    ~TimerQueue();

    // delay 是相对当前时间的延迟；intervalMs > 0 表示周期定时器，0 表示一次性。
    // 返回的 TimerId 可用于 cancel。
    TimerId addTimer(TimerCallback cb, std::chrono::milliseconds delay, int64_t intervalMs = 0);

    // 取消定时器；定时器已经触发或已取消时是安全的空操作。
    void cancel(TimerId timerId);

private:
    struct Timer {
        Timer(TimerCallback cb, TimePoint expiration, int64_t intervalMs, uint64_t sequence)
            : callback(std::move(cb)),
              expiration(expiration),
              intervalMs(intervalMs),
              sequence(sequence) {}

        TimerCallback callback;
        TimePoint expiration;  // 下次到期时间
        int64_t intervalMs;    // 0 = 一次性；>0 = 周期（毫秒）
        uint64_t sequence;     // 唯一编号，也用于取消
    };

    using Entry = std::pair<TimePoint, uint64_t>;  // (到期时间, sequence)

    void addTimerInLoop(const std::shared_ptr<Timer>& timer);
    void cancelInLoop(TimerId timerId);
    void handleRead();  // timerfd 可读：处理到期定时器
    void resetTimerfd();  // 重新装载到最早到期时间；队列为空则 disarm
    void armTimerfd(TimePoint when);

    EventLoop* loop_;
    int timerfd_;
    std::unique_ptr<Channel> channel_;

    // 按到期时间排序；key 中的 sequence 用来区分同一时刻的多个定时器
    std::map<Entry, std::shared_ptr<Timer>> timers_;

    // sequence -> Timer，用于按 TimerId 快速取消
    std::unordered_map<uint64_t, std::shared_ptr<Timer>> activeTimers_;

    std::atomic<uint64_t> sequence_{0};
};
