#include "Thread.h"
#include "CurrentThread.h"
#include <semaphore.h> 

std::atomic_int32_t Thread::numCreated_(0);

Thread::Thread(ThreadFunc func, const std::string& name)
    : started_(false),
      joined_(false),
      tid_(0),
      func_(std::move(func)),
      name_(name),
      latch_(1)
{
    setDefaultName();
}

Thread::~Thread()
{
    // 如果析构时发现子线程没有 join() 或 detach() ，系统会调用 std::terminate() 导致进程崩溃
    if (started_ && !joined_)
    {
        thread_->detach();
    }
}

void Thread::start()
{
    started_ = true;
    thread_ = std::make_shared<std::thread>([&]() {
        // 获取TID
        tid_ = CurrentThread::tid();
        // 唤醒主线程
        latch_.countDown();
        // 执行业务逻辑
        func_();
    });

    // 必须等待子线程获取到 TID
    latch_.wait();
}

//等待子线程返回
void Thread::join()
{
    joined_ = true;
    thread_->join();
}

void Thread::setDefaultName()
{
    int num = ++numCreated_;
    if (name_.empty())
    {
        char buf[32] = {0};
        snprintf(buf, sizeof(buf), "Thread%d", num);
        name_ = buf;
    }
}