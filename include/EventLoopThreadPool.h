#pragma once

#include "noncopyable.h"

#include <vector>
#include <string>
#include <memory>
#include <functional>

class EventLoop;
class EventLoopThread;

class EventLoopThreadPool: noncopyable {
public:
    using ThreadInitCallbcak = std::function<void(EventLoop*)>;

    EventLoopThreadPool(EventLoop* baseLoop, const std::string& name);
    ~EventLoopThreadPool();

    //设置线程数，默认为0，即只有主线程（Main Reactor）
    void setThreadNum(int num) { numThread_ = num; }
    //启动线程池
    void start(const ThreadInitCallbcak& cb = ThreadInitCallbcak());
    //如果工作在多线程，默认以轮询方式分配连接给subLoop
    EventLoop* getNextLoop();
    //获取所有subLoop
    std::vector<EventLoop*> getAllLoop();

    bool started() const { return started_; }
    const std::string& name() const { return name_; }
private:
    EventLoop* baseLoop_; //创建的第一个EventLoop(Main Reactor)
    std::string name_;
    bool started_;
    int numThread_; //线程池中线程的数量，当设置为0（默认）退化为单线程模型（只有Main Reactor）
    int next_;

    std::vector<std::unique_ptr<EventLoopThread>> threads_; //真正持有线程对象的地方
    std::vector<EventLoop*> loops_;
};  