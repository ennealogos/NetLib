// 定时器功能测试：
//   1. runAfter 一次性定时器能按时触发；
//   2. runEvery 周期定时器能重复触发；
//   3. cancelTimer 能停止周期定时器；
//   4. 程序能正常退出。
#include <chrono>
#include <iostream>

#include "EventLoop.h"
#include "Logger.h"

int main() {
    EventLoop loop;
    const auto start = std::chrono::steady_clock::now();

    int repeatCount = 0;
    bool oneShotFired = false;
    TimerId repeatId;

    TimerId oneShotId = loop.runAfter(100, [&]() {
        oneShotFired = true;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "[oneshot] fired after " << elapsed << " ms" << std::endl;
    });

    repeatId = loop.runEvery(50, [&]() {
        ++repeatCount;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "[repeat] count=" << repeatCount << " elapsed=" << elapsed << " ms" << std::endl;

        if (repeatCount == 3) {
            loop.cancelTimer(repeatId);
            std::cout << "[repeat] canceled" << std::endl;
        }
    });

    loop.runAfter(400, [&]() {
        std::cout << "[quit] repeatCount=" << repeatCount << std::endl;
        loop.quit();
    });

    loop.loop();

    int failures = 0;
    if (!oneShotFired) {
        std::cerr << "FAILED: one-shot timer did not fire" << std::endl;
        ++failures;
    }
    if (repeatCount != 3) {
        std::cerr << "FAILED: expected 3 repeats, got " << repeatCount << std::endl;
        ++failures;
    }

    if (failures == 0) {
        std::cout << "timer test PASSED" << std::endl;
        return 0;
    }
    return 1;
}
