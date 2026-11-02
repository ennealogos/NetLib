#pragma once

#include "noncopyable.h"
#include "Callbacks.h"
#include "Buffer.h"
#include "InetAddress.h"
#include "Timestamp.h"

#include <string>
#include <atomic>
#include <any>

class Socket;
class Channel;
class EventLoop;


//继承了std::enable_shared_from_this<TcpConnection>后
//可以通过方法shared_from_this()创建一个指向自身的share_ptr用以延长生命周期
class TcpConnection: noncopyable, public std::enable_shared_from_this<TcpConnection> {
public:
    TcpConnection(EventLoop* loop, 
                    const std::string& name, 
                    int socketfd, 
                    const InetAddress& localAddr,
                    const InetAddress& peerAddr);
    ~TcpConnection();

    //获取成员信息的接口
    EventLoop* getLoop() const { return loop_; }
    const std::string& name() { return name_; }
    const InetAddress& localAddress() { return localAddr_; }
    const InetAddress& peerAddress() { return peerAddr_; }

    //连接是否已建立
    bool connected() const { return state_ == kConnected; }
    bool disconnected() const { return state_ == kDisconnected; }
    //发送数据
    void send(const std::string& buf);
    void send(const void* data, size_t len);
    void send(Buffer* buf);
    //关闭连接
    void shutdown();
    // 主动调用 handleClose，强制关闭连接
    void forceClose();
    //连接建立
    void connectionEstablished();
    //连接销毁
    void connectionDestroyed();

    //设置回调
    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback_ = cb; }
    void setWriteCompleteCallback(const WriteCompleteCallback& cb) { writeCompleteCallback_ = cb; }
    void setHighWaterMarkCallback(const HighWaterMarkCallback& cb, size_t highWaterMark) { 
        highWaterMarkCallback_ = cb; 
        highWaterMark_ = highWaterMark;
    }
    void setColseCallback(const CloseCallback& cb) { closeCallback_ = cb; }

    // 上下文支持（用于 httpserver 的 HttpContext 等）
    void setContext(const std::any& context) { context_ = context; }
    const std::any& getContext() const { return context_; }
    std::any* getMutableContext() { return &context_; }

private:
    enum StateE {
        kConnecting, //正在连接
        kConnected,  //已连接
        kDisconnecting, //正在断开连接
        kDisconnected, //已经断开连接
    };

    void setState(StateE state) { state_ = state; }

    void sendInLoop(const void* data, size_t len);
    void shutdownInLoop();

    //事件处理回调
    void handleRead(Timestamp receiveTime);
    void handleWrite();
    void handleClose();
    void handleError();

    //所属的loop（线程），由TcpServer中创建的线程数决定，若为多Reactor模型则指向subLoop，否则指向baseLoop
    EventLoop* loop_;
    std::string name_;
    std::atomic_int state_;
    bool reading;

    //这个连接持有的资源
    std::unique_ptr<Socket> socket_;
    std::unique_ptr<Channel> channel_;

    const InetAddress localAddr_; // 本地ip和端口
    const InetAddress peerAddr_;  // 对端IP和端口

    //回调函数
    //用户注册到TcpServer，TcpServer传递给TcpConnection，TcpConnection再传递给Channel
    ConnectionCallback connectionCallback_; //有新连接的回调 同时通过该函数向上通知应用层连接关闭
    MessageCallback messageCallback_;   //有读写消息时的回调
    WriteCompleteCallback writeCompleteCallback_;   //消息发送完成后的回调函数
    HighWaterMarkCallback highWaterMarkCallback_;   //发送缓冲区堆积太满时调，流控用
    CloseCallback closeCallback_;   //内部使用，通知TcpServer移除自己
    size_t highWaterMark_; //发送缓冲区拥挤标准

    //数据缓冲区
    Buffer inputBuffer_; //接收数据的缓冲区
    Buffer outputBuffer_; //发送数据的缓冲区，用户send向这个缓冲区写

    // 通用上下文（供上层 httpserver 存储 HttpContext）
    std::any context_;
};