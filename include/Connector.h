#pragma once

#include "noncopyable.h"
#include "InetAddress.h"

#include <atomic>
#include <functional>
#include <memory>

class EventLoop;
class Channel;

// Connector：客户端侧的“拨号器”，只负责建立一条 TCP 连接。
//
// 设计要点：
// 1. 非阻塞 connect：
//    socket 以 SOCK_NONBLOCK 创建，connect() 返回 EINPROGRESS 后，
//    通过 Channel 监听 EPOLLOUT；可写时用 getsockopt(SO_ERROR) 判断连接结果。
// 2. fd 所有权转移：
//    连接成功后通过 NewConnectionCallback 把 fd 交给上层（TcpClient），
//    Connector 之后不再持有该 fd。
// 3. 线程模型：
//    sockfd_ / channel_ / state_ 只在 loop_ 所在线程访问；
//    start() / restart() / stop() 可在任意线程调用，内部会 runInLoop 投递到 loop_ 线程。
// 4. 失败重试：
//    指数退避（500ms → 1s → 2s → ... → 30s），stop() 会关闭自动重试。
class Connector : public std::enable_shared_from_this<Connector>, noncopyable {
public:
    // 连接成功回调：sockfd 的所有权交给调用方；
    // peerAddr 是服务器地址（方便上层给连接命名、打日志）。
    using NewConnectionCallback = std::function<void(int sockfd, const InetAddress& peerAddr)>;

    Connector(EventLoop* loop, const InetAddress& serverAddr);
    ~Connector();

    // 设置连接成功回调，必须在 start() 之前设置。
    void setNewConnectionCallback(NewConnectionCallback cb) { callback_ = std::move(cb); }

    // 开始连接（线程安全、幂等：正在连接时重复调用不会发起多条连接）。
    void start();

    // 连接断开后重新发起连接（由 TcpClient 在 close 回调中调用）。
    void restart();

    // 停止连接与自动重试（线程安全）。
    void stop();

private:
    enum State {
        kDisconnected,  // 没有正在进行中的连接（连接成功后也会回到这个状态）
        kConnecting     // 非阻塞 connect 进行中
    };

    // 以下函数只在 loop_ 所在线程执行
    void startInLoop();
    void connect();
    void stopInLoop();

    // Channel 可写：非阻塞 connect 结束（成功或失败）
    void handleWrite();

    // Channel 出错：关闭 fd 并按退避策略重试
    void handleError();

    // 从 poller 摘除临时 Channel，并安全地延迟销毁
    // （handleEvent 回调栈上不能立即 delete Channel）
    void releaseChannel();

    // 延迟重试：指数退避
    void retryLater();

    EventLoop* loop_;
    InetAddress serverAddr_;  // 服务器地址

    // 以下成员只在 loop_ 线程访问
    std::unique_ptr<Channel> channel_;  // 连接建立期间用于监听可写事件的临时 Channel
    int sockfd_ = -1;                   // 连接建立期间持有的 fd；成功后置 -1
    State state_ = kDisconnected;

    NewConnectionCallback callback_;

    // 重试控制
    std::atomic<bool> retry_{true};  // 是否允许自动重连（stop() 置 false）
    int retryDelayMs_ = 500;         // 当前退避时长（只在 loop_ 线程读写）
    static constexpr int kInitRetryDelayMs = 500;
    static constexpr int kMaxRetryDelayMs = 30000;
};
