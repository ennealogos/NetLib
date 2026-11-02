#include "EventLoopThread.h"
#include "EventLoop.h"
#include "CurrentThread.h"

#include <cstdio>
#include <unistd.h>

// 子线程 threadFunc 内、进入 loop() 之前被调用（由 EventLoopThread 持有）
void threadInitCallback(EventLoop* loop) {
    printf("[threadInitCallback] tid=%d isInLoop=%d loop=%p\n",
           CurrentThread::tid(), loop->isInLoopThread(), (void*)loop);
}

int main() {
    printf("[main] tid=%d\n", CurrentThread::tid());

    // ① 构造：只组装线程（std::bind threadFunc），并不启动
    EventLoopThread loopThread(threadInitCallback, "testLoopThread");
    printf("[main] EventLoopThread constructed\n");

    // ② startLoop：主线程启动子线程，并阻塞等待子线程把 EventLoop 地址写入 loop_
    EventLoop* loop = loopThread.startLoop();
    printf("[main] startLoop returned, subLoop=%p\n", (void*)loop);

    // ③ 跨线程投递：主线程往子线程的 EventLoop 投递任务
    //    runInLoop 发现不在 loop 线程 → 转成 queueInLoop + wakeUp 唤醒子线程
    loop->runInLoop([loop]() {
        printf("[callback] tid=%d isInLoop=%d\n",
               CurrentThread::tid(), loop->isInLoopThread());
        loop->quit(); // 子线程执行完回调后退出事件循环
    });
    printf("[main] task queued\n");

    // ④ 给子线程一点时间执行回调并退出 loop
    sleep(1);
    printf("[main] leaving main, destructor will quit+join\n");
    return 0;
}
