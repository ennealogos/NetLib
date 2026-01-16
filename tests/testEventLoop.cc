#include "EventLoop.h"
#include "CurrentThread.h"
#include <iostream>
#include <thread>
#include <unistd.h> // for sleep

EventLoop* g_loop;

// 这是一个在子线程中运行的函数
void threadFunc() {
    printf("threadFunc(): pid = %d, tid = %d\n", getpid(), CurrentThread::tid());
    
    // 模拟一些耗时操作
    printf("threadFunc(): sleeping for 3 seconds...\n");
    sleep(3);

    // 跨线程调用：在子线程中往 g_loop (主线程) 添加任务
    printf("threadFunc(): calling queueInLoop...\n");
    g_loop->queueInLoop([](){
        printf("callback(): executed in EventLoop thread! tid = %d\n", CurrentThread::tid());
        
        // 验证确实是在主线程执行的
        if (g_loop->isInLoopThread()) {
            printf("callback(): VERIFIED -> Running in IO thread.\n");
        } else {
            printf("callback(): ERROR -> Running in WRONG thread.\n");
        }

        // 任务做完后，退出循环
        printf("callback(): calling quit()...\n");
        g_loop->quit();
    });
}

int main() {
    printf("main(): pid = %d, tid = %d\n", getpid(), CurrentThread::tid());

    EventLoop loop;
    g_loop = &loop; // 全局指针指向主 loop

    // 启动一个子线程
    std::thread t(threadFunc);

    // 启动事件循环
    // 预期行为：
    // 1. loop() 会调用 poll() 并阻塞在这里。
    // 2. 3秒后，子线程调用 queueInLoop，向 eventfd 写数据。
    // 3. poll() 监测到 eventfd 可读，立即返回。
    // 4. loop() 处理 wakeupChannel 的读事件（清空 eventfd）。
    // 5. loop() 执行 doPendingFunctors，运行上面的 lambda 回调。
    // 6. 回调中调用 quit()，循环结束。
    printf("main(): EventLoop starting...\n");
    loop.loop(); 

    // 等待子线程结束
    t.join();
    printf("main(): EventLoop exited. Test PASSED.\n");

    return 0;
}