#include <iostream>
#include <vector>
#include <unistd.h> // for pipe, write, close
#include <string.h> // for memset
#include <assert.h>

#include "Channel.h"
#include "Poller.h"
#include "EventLoop.h"
#include "Timestamp.h"
#include "Logger.h"

// ==========================================================
// MOCK EventLoop
// 为了让 Channel 能调用 loop_->updateChannel，我们需要模拟它
// ==========================================================

// 定义一个全局 Poller 指针，让 MockEventLoop 能找到它
Poller* g_poller = nullptr;

EventLoop::EventLoop() {}
EventLoop::~EventLoop() {}

// 当 Channel 调用 update() 时，会调这个函数
void EventLoop::updateChannel(Channel* channel) {
    std::cout << "[MockLoop] updateChannel fd=" << channel->fd() << std::endl;
    if (g_poller) {
        g_poller->updateChannel(channel);
    }
}

// 当 Channel 调用 remove() 时，会调这个函数
void EventLoop::removeChannel(Channel* channel) {
    std::cout << "[MockLoop] removeChannel fd=" << channel->fd() << std::endl;
    if (g_poller) {
        g_poller->removeChannel(channel);
    }
}

// ==========================================================
// 测试逻辑
// ==========================================================

int main() {
    // 1. 创建 Mock Loop
    EventLoop loop;
    
    // 2. 创建 Poller (EPollPoller)
    // newDefaultPoller 会根据环境变量返回 EPollPoller 实例
    Poller* poller = Poller::newDefaultPoller(&loop);
    g_poller = poller; // 挂载到全局，给 MockLoop 用

    if (poller == nullptr) {
        std::cerr << "Failed to create poller!" << std::endl;
        return 1;
    }

    // 3. 创建一个 Linux 管道 (Pipe) 用来产生真实的读写事件
    // pipefd[0] 是读端，pipefd[1] 是写端
    int pipefd[2];
    if (::pipe(pipefd) == -1) {
        perror("pipe error");
        return 1;
    }
    std::cout << "Pipe created. Read-fd=" << pipefd[0] << ", Write-fd=" << pipefd[1] << std::endl;

    // 4. 创建 Channel 监控管道的读端 (pipefd[0])
    Channel channel(&loop, pipefd[0]);
    
    // 设置回调函数
    channel.setReadCallback([&](Timestamp time) {
        std::cout << "\n[Callback] Read Event Triggered! Time: " << time.toString() << std::endl;
        
        // 真的去读一下数据，防止水平触发(LT)模式下一直触发
        char buf[1024] = {0};
        ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        std::cout << "[Callback] Read " << n << " bytes: " << buf << std::endl;
    });

    // 5. 开启读取 (这会调用 loop->updateChannel -> poller->updateChannel -> epoll_ctl ADD)
    std::cout << "\nStep 1: Enable Reading..." << std::endl;
    channel.enableReading();

    // 验证 Channel 是否加入了 Poller
    if (poller->hasChannel(&channel)) {
        std::cout << "-> Success: Channel added to Poller." << std::endl;
    } else {
        std::cerr << "-> Error: Channel NOT found in Poller." << std::endl;
    }

    // 6. 模拟 Poll 等待 (此时管道没数据，应该超时)
    std::cout << "\nStep 2: Polling (Expect Timeout)..." << std::endl;
    std::vector<Channel*> activeChannels;
    Timestamp now = poller->poll(1000, &activeChannels); // 等待 1 秒
    
    if (activeChannels.empty()) {
        std::cout << "-> Success: Poll timeout, no events (as expected)." << std::endl;
    } else {
        std::cerr << "-> Error: Unexpected events!" << std::endl;
    }

    // 7. 制造事件：往管道写端写入数据
    std::cout << "\nStep 3: Writing data to pipe..." << std::endl;
    const char* msg = "Hello Muduo!";
    ::write(pipefd[1], msg, strlen(msg));

    // 8. 再次 Poll (这次应该能抓到事件)
    std::cout << "Step 4: Polling again (Expect Event)..." << std::endl;
    activeChannels.clear();
    now = poller->poll(1000, &activeChannels);

    if (!activeChannels.empty()) {
        std::cout << "-> Success: Got " << activeChannels.size() << " active channel(s)." << std::endl;
        
        // 执行回调
        for (Channel* ch : activeChannels) {
            ch->handleEvent(now);
        }
    } else {
        std::cerr << "-> Error: Poll failed to detect data!" << std::endl;
    }

    // 9. 移除 Channel
    std::cout << "\nStep 5: Remove Channel..." << std::endl;
    channel.disableAll(); // 先 disable
    channel.remove();     // 再 remove

    if (!poller->hasChannel(&channel)) {
        std::cout << "-> Success: Channel removed from Poller." << std::endl;
    } else {
        std::cerr << "-> Error: Channel still in Poller." << std::endl;
    }

    // 清理资源
    delete poller;
    ::close(pipefd[0]);
    ::close(pipefd[1]);

    return 0;
}