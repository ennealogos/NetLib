#pragma once

#include "noncopyable.h"
#include "Callbacks.h"
#include "InetAddress.h"

#include <memory>
#include <mutex>
#include <string>

class EventLoop;
class Connector;
class TcpConnection;

// TcpClient：客户端连接管理器。
//
// 组成：
//   Connector      负责“拨号”（建立 TCP 连接、失败重试）
//   TcpConnection  负责连接建立后的收发与事件回调
//
// 使用方式：
//   auto client = std::make_shared<TcpClient>(loop, InetAddress(port, ip), "name");
//   client->setConnectionCallback(...);
//   client->setMessageCallback(...);
//   client->connect();
//
// 注意：
//   1. TcpClient 必须由 std::shared_ptr 管理（内部使用 shared_from_this）；
//   2. setXxxCallback 必须在 connect() 之前调用；
//   3. 需要在 EventLoop 销毁之前销毁 TcpClient。
class TcpClient : public std::enable_shared_from_this<TcpClient>, noncopyable {
public:
    TcpClient(EventLoop* loop, const InetAddress& serverAddr, const std::string& name);
    ~TcpClient();

    // 发起连接（线程安全）；连接失败会由 Connector 自动退避重试
    void connect();

    // 主动断开当前连接，并停止自动重连（线程安全）
    void disconnect();

    // 与 disconnect 类似，语义上更明确：停止客户端
    void stop();

    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback_ = cb; }
    void setWriteCompleteCallback(const WriteCompleteCallback& cb) { writeCompleteCallback_ = cb; }

    // 返回当前连接；未连接时返回空指针（线程安全）
    TcpConnectionPtr getConnection() const;

private:
    // 以下函数只在 loop_ 所在线程执行
    void connectInLoop();
    void disconnectInLoop();
    void newConnection(int sockfd, const InetAddress& peerAddr);
    void removeConnection(const TcpConnectionPtr& conn);

    EventLoop* loop_;
    const InetAddress serverAddr_;
    const std::string name_;

    std::shared_ptr<Connector> connector_;

    mutable std::mutex mutex_;
    TcpConnectionPtr connection_;

    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    WriteCompleteCallback writeCompleteCallback_;

    bool retry_ = true;   // 是否在连接断开后自动重连（只在 loop 线程访问）
    int nextConnId_ = 0;  // 连接编号（只在 loop 线程访问）
};
