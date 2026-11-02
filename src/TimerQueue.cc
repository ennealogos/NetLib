#include "TimerQueue.h"

#include "Channel.h"
#include "EventLoop.h"
#include "Logger.h"
#include "Timestamp.h"

#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>
#include <vector>

TimerQueue::TimerQueue(EventLoop* loop)
    : loop_(loop),
      timerfd_(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)),
      channel_(new Channel(loop, timerfd_)) {
    if (timerfd_ < 0) {
        LOG_FATAL << "TimerQueue::TimerQueue - timerfd_create failed, errno=" << errno;
    }

    // timerfd 可读时调用 handleRead()，参数 Timestamp 用不到
    channel_->setReadCallback([this](Timestamp) { handleRead(); });
    channel_->enableReading();
}

TimerQueue::~TimerQueue() {
    // 从 poller 摘除 timerfd，再关闭它
    channel_->disableAll();
    channel_->remove();
    ::close(timerfd_);
}

TimerId TimerQueue::addTimer(TimerCallback cb, std::chrono::milliseconds delay, int64_t intervalMs) {
    const uint64_t seq = ++sequence_;

    // 到期时间在调用线程计算；真正插入队列由 loop 线程完成
    auto timer = std::make_shared<Timer>(std::move(cb), Clock::now() + delay, intervalMs, seq);

    loop_->runInLoop([this, timer]() { addTimerInLoop(timer); });
    return TimerId(seq);
}

void TimerQueue::cancel(TimerId timerId) {
    if (!timerId.valid()) {
        return;
    }
    loop_->runInLoop([this, timerId]() { cancelInLoop(timerId); });
}

void TimerQueue::addTimerInLoop(const std::shared_ptr<Timer>& timer) {
    const bool earliest =
        timers_.empty() || timer->expiration < timers_.begin()->first.first;

    timers_.emplace(Entry(timer->expiration, timer->sequence), timer);
    activeTimers_[timer->sequence] = timer;

    // 只有新定时器成为“最早到期”时才需要重新装载 timerfd
    if (earliest) {
        resetTimerfd();
    }
}

void TimerQueue::cancelInLoop(TimerId timerId) {
    auto it = activeTimers_.find(timerId.value());
    if (it == activeTimers_.end()) {
        return;  // 已触发或已取消
    }

    const std::shared_ptr<Timer> timer = it->second;
    activeTimers_.erase(it);

    const Entry entry(timer->expiration, timer->sequence);
    const bool wasEarliest = !timers_.empty() && timers_.begin()->first == entry;

    timers_.erase(entry);

    // 如果取消的是最早到期的定时器，需要重新装载
    if (wasEarliest) {
        resetTimerfd();
    }
}

void TimerQueue::handleRead() {
    // 读出到期次数（必须读，否则 timerfd 会一直可读）
    uint64_t expirations = 0;
    const ssize_t n = ::read(timerfd_, &expirations, sizeof(expirations));
    if (n != static_cast<ssize_t>(sizeof(expirations))) {
        LOG_ERROR << "TimerQueue::handleRead - read " << n << " bytes, errno=" << errno;
        return;
    }

    const TimePoint now = Clock::now();
    std::vector<std::shared_ptr<Timer>> expired;

    // 收集所有已到期定时器
    while (!timers_.empty() && timers_.begin()->first.first <= now) {
        auto timer = timers_.begin()->second;
        timers_.erase(timers_.begin());

        if (timer->intervalMs > 0) {
            // 周期定时器：更新到期时间后重新入队
            timer->expiration = now + std::chrono::milliseconds(timer->intervalMs);
            timers_.emplace(Entry(timer->expiration, timer->sequence), timer);
        } else {
            // 一次性定时器：从 active 表移除
            activeTimers_.erase(timer->sequence);
        }

        expired.push_back(std::move(timer));
    }

    // 先重新装载 timerfd，再执行回调：
    // 回调里可能 addTimer/cancelTimer，不能影响本轮已经收集好的到期列表。
    resetTimerfd();

    for (auto& timer : expired) {
        timer->callback();
    }
}

void TimerQueue::resetTimerfd() {
    if (timers_.empty()) {
        // disarm：it_value 全 0 表示不再触发
        struct itimerspec spec {};
        ::timerfd_settime(timerfd_, 0, &spec, nullptr);
        return;
    }

    armTimerfd(timers_.begin()->first.first);
}

void TimerQueue::armTimerfd(TimePoint when) {
    // timerfd 使用相对时间装载（flags = 0）
    auto delay = std::chrono::duration_cast<std::chrono::nanoseconds>(when - Clock::now());
    if (delay.count() <= 0) {
        delay = std::chrono::nanoseconds(1);  // 已到期：尽快触发
    }

    struct itimerspec spec {};
    spec.it_value.tv_sec = static_cast<time_t>(delay.count() / 1000000000LL);
    spec.it_value.tv_nsec = static_cast<long>(delay.count() % 1000000000LL);

    if (::timerfd_settime(timerfd_, 0, &spec, nullptr) < 0) {
        LOG_ERROR << "TimerQueue::armTimerfd - timerfd_settime failed, errno=" << errno;
    }
}
