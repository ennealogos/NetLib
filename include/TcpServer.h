#pragma once

#include "noncopyable.h"
#include "InetAddress.h"
#include "EventLoop.h"
#include "EventLoopThreadPool.h"
#include "TcpConnection.h"
#include "Acceptor.h"
#include "Callbacks.h"

#include <unordered_map>
#include <string>
#include <memory>
#include <functional>
#include <atomic>

class TcpServer: noncopyable {
public:
    using ThreadInitCallback = std::function<void(EventLoop*)>;

    enum Option {
        kReusePort,     //允许重用本地端口
        kNoReusePort,   //不允许重用本地端口
    };

    TcpServer(EventLoop* loop, 
              const InetAddress& listenAddr, 
              const std::string& name, 
              Option option = kNoReusePort);
    ~TcpServer();

    const std::string& name() const { return name_; }
    const std::string& ipPort() const { return ipPort_; }
    EventLoop* getLoop() const { return baseLoop_; }

    //设置子线程数量
    void setThreadNum(int num);

    //如果没有在监听，则启动
    void start();

    //开放给用户设置回调函数
    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback_ = cb; }
    void setWriteCompleteCallback(const WriteCompleteCallback& cb) { writeCompleteCallback_ = cb; }
    void setThreadInitCallback(const ThreadInitCallback& cb) { threadInitCallback_ = cb; }

private:
    void newConnection(int socketfd, const InetAddress& peerAddr);
    void removeConnection(const TcpConnectionPtr& conn);
    void removeConnectionInLoop(const TcpConnectionPtr& conn);

    EventLoop* baseLoop_; //用户创建的EventLoop对象，主线程用
    std::string name_; //服务器名称
    std::string ipPort_; //IP端口字符串
    std::unique_ptr<Acceptor> acceptor_; //监听新连接

    //线程池资源
    std::shared_ptr<EventLoopThreadPool> threadPool_; //子线程池

   //核心业务回调，用户设置给server，server传给connection
    ConnectionCallback connectionCallback_; //连接建立回调
    MessageCallback messageCallback_; //消息到来回调
    WriteCompleteCallback writeCompleteCallback_; //消息发送完成
    ThreadInitCallback threadInitCallback_; //子线程创建完成后执行的回调

    std::atomic_int started_;

    int nextConnId_;

    //管理活跃连接
    using ConnectionMap =  std::unordered_map<std::string,TcpConnectionPtr>;
    ConnectionMap connections_;
};