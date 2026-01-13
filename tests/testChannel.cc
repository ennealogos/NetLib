#include <iostream>
#include <sys/epoll.h> // 为了使用 EPOLLIN 等宏
#include "Channel.h"
#include "EventLoop.h"
#include "Logger.h"

// ==========================================================
// MOCK (打桩) 实现
// 因为我们还没写 EventLoop.cc，为了让 Channel 能跑起来，
// 我们在这里手动实现 EventLoop 被 Channel 调用的方法。
// ==========================================================

EventLoop::EventLoop() {}
EventLoop::~EventLoop() {}

void EventLoop::updateChannel(Channel* channel) {
    std::cout << "[MockEventLoop] updateChannel called. fd=" << channel->fd() 
              << " events=" << channel->events() << " index=" << channel->index() << std::endl;
}

void EventLoop::removeChannel(Channel* channel) {
    std::cout << "[MockEventLoop] removeChannel called. fd=" << channel->fd() << std::endl;
}

// ==========================================================
// 测试逻辑
// ==========================================================

int main() {
    // 1. 创建假的 Loop 和 Channel
    EventLoop loop;
    int fd = 10; // 假装是一个 socket fd
    Channel channel(&loop, fd);

    std::cout << "Test 1: Basic Info" << std::endl;
    std::cout << "FD: " << channel.fd() << " (Expected: 10)" << std::endl;
    std::cout << "Index: " << channel.index() << " (Expected: -1)" << std::endl;

    // 2. 测试开启读事件
    // 预期：channel 内部 events_ 变为 EPOLLIN，并调用 loop->updateChannel
    std::cout << "\nTest 2: Enable Reading" << std::endl;
    channel.enableReading(); 
    if (channel.events() & EPOLLIN) {
        std::cout << "-> Success: EPOLLIN is set." << std::endl;
    } else {
        std::cout << "-> Failure: EPOLLIN is NOT set." << std::endl;
    }

    // 3. 测试开启写事件 (同时保持读)
    // 预期：events_ 变为 EPOLLIN | EPOLLOUT
    std::cout << "\nTest 3: Enable Writing" << std::endl;
    channel.enableWriting();
    if ((channel.events() & EPOLLIN) && (channel.events() & EPOLLOUT)) {
        std::cout << "-> Success: EPOLLIN | EPOLLOUT is set." << std::endl;
    }

    // 4. 测试关闭所有事件
    std::cout << "\nTest 4: Disable All" << std::endl;
    channel.disableAll();
    if (channel.events() == 0) {
        std::cout << "-> Success: No events set." << std::endl;
    }

    // 5. 测试回调函数 (核心)
    // 我们手动设置 revents_，模拟 epoll_wait 返回了事件
    std::cout << "\nTest 5: Handle Event (Callback)" << std::endl;
    
    bool readCalled = false;
    bool writeCalled = false;

    // 设置回调
    channel.setReadCallback([&](Timestamp receiveTime){
        std::cout << "-> Read Callback triggered! Time: " << receiveTime.toString() << std::endl;
        readCalled = true;
    });
    channel.setWriteCallback([&]{
        std::cout << "-> Write Callback triggered!" << std::endl;
        writeCalled = true;
    });

    // 模拟：Poller 告诉 Channel，读事件发生了
    channel.enableReading(); // 必须先开启读，否则 revents & events 可能不匹配（虽然 Channel 没做这个校验，但这是逻辑）
    channel.set_revents(EPOLLIN); 
    
    // 执行处理
    channel.handleEvent(Timestamp::now());

    if (readCalled && !writeCalled) {
        std::cout << "-> Success: Read callback called correctly." << std::endl;
    } else {
        std::cout << "-> Failure: Callback logic error." << std::endl;
    }

    return 0;
}