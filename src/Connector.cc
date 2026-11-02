#include "Connector.h"

#include "Channel.h"
#include "EventLoop.h"
#include "Logger.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// 创建非阻塞 socket：
//   SOCK_NONBLOCK：connect 不会阻塞，返回 EINPROGRESS 后等 EPOLLOUT
//   SOCK_CLOEXEC：exec 后自动关闭，避免 fd 泄漏到子进程
int createNonblockingSocket() {
    return ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
}

}  // namespace

Connector::Connector(EventLoop* loop, const InetAddress& serverAddr)
    : loop_(loop), serverAddr_(serverAddr) {}

Connector::~Connector() {
    // 析构时不再走 runInLoop（shared_from_this 在析构中不可用），直接清理。
    // 约定：Connector 应该在 loop_ 线程中销毁，或确保 EventLoop 已停止。
    retry_.store(false);

    if (channel_) {
        channel_->disableAll();
        channel_->remove();
        channel_.reset();
    }

    if (sockfd_ >= 0) {
        ::close(sockfd_);
        sockfd_ = -1;
    }
}

void Connector::start() {
    retry_.store(true);
    auto self = shared_from_this();
    loop_->runInLoop([self]() { self->startInLoop(); });
}

void Connector::restart() {
    retry_.store(true);
    auto self = shared_from_this();
    loop_->runInLoop([self]() {
        self->retryDelayMs_ = kInitRetryDelayMs;
        if (self->state_ == kDisconnected) {
            self->startInLoop();
        }
    });
}

void Connector::stop() {
    retry_.store(false);
    auto self = shared_from_this();
    loop_->runInLoop([self]() { self->stopInLoop(); });
}

void Connector::startInLoop() {
    // stop() 之后，延迟重试线程可能仍会投递 startInLoop，这里再检查一次
    if (!retry_.load()) {
        return;
    }

    // 正在连接时重复 start() 直接忽略，保证幂等
    if (state_ != kDisconnected) {
        return;
    }

    connect();
}

void Connector::connect() {
    int sockfd = createNonblockingSocket();
    if (sockfd < 0) {
        LOG_ERROR << "Connector::connect - socket() failed, errno=" << errno;
        retryLater();
        return;
    }

    int ret = ::connect(sockfd,
                        reinterpret_cast<const sockaddr*>(serverAddr_.getSockAddr()),
                        sizeof(sockaddr_in));
    int savedErrno = (ret == 0) ? 0 : errno;

    switch (savedErrno) {
        case 0:
        case EISCONN:
            // 立即连接成功（例如本机回环），直接交给上层
            state_ = kDisconnected;
            retryDelayMs_ = kInitRetryDelayMs;

            if (callback_) {
                callback_(sockfd, serverAddr_);  // fd 所有权转移给上层
            } else {
                ::close(sockfd);  // 没人接管，避免 fd 泄漏
            }
            return;

        case EINPROGRESS:
        case EINTR:
            // 连接进行中：注册临时 Channel，等待 EPOLLOUT
            sockfd_ = sockfd;
            state_ = kConnecting;

            channel_.reset(new Channel(loop_, sockfd_));
            {
                auto self = shared_from_this();
                channel_->setWriteCallback([self]() { self->handleWrite(); });
                channel_->setErrorCallback([self]() { self->handleError(); });
            }
            channel_->enableWriting();
            return;

        case EAGAIN:
        case EADDRINUSE:
        case EADDRNOTAVAIL:
        case ECONNREFUSED:
        case ENETUNREACH:
        case EHOSTUNREACH:
            // 可预期的连接失败：关闭 fd，等待退避后重试
            ::close(sockfd);
            retryLater();
            return;

        default:
            LOG_ERROR << "Connector::connect - connect() failed: "
                      << std::strerror(savedErrno);
            ::close(sockfd);
            retryLater();
            return;
    }
}

void Connector::handleWrite() {
    if (state_ != kConnecting) {
        return;
    }

    // EPOLLOUT 只说明“连接有结果了”，成功与否必须用 SO_ERROR 判断
    int err = 0;
    socklen_t len = sizeof(err);
    if (::getsockopt(sockfd_, SOL_SOCKET, SO_ERROR, &err, &len) < 0) {
        err = errno;
    }

    if (err != 0) {
        LOG_ERROR << "Connector::handleWrite - connect failed: " << std::strerror(err);
        handleError();
        return;
    }

    // 连接成功：把临时 Channel 从 poller 摘掉，然后把 fd 交给上层
    state_ = kDisconnected;
    retryDelayMs_ = kInitRetryDelayMs;

    releaseChannel();

    int fd = sockfd_;
    sockfd_ = -1;  // 防止 Connector 析构时重复 close

    if (callback_) {
        callback_(fd, serverAddr_);  // fd 所有权转移给上层
    } else {
        ::close(fd);
    }
}

void Connector::handleError() {
    if (state_ != kConnecting) {
        return;
    }

    // 读取真正的连接错误；直接打印 errno 可能是上一个系统调用残留的值
    int err = 0;
    socklen_t len = sizeof(err);
    if (::getsockopt(sockfd_, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err != 0) {
        LOG_ERROR << "Connector::handleError - " << std::strerror(err);
    } else {
        LOG_ERROR << "Connector::handleError - connection error, errno=" << errno;
    }

    state_ = kDisconnected;

    releaseChannel();

    if (sockfd_ >= 0) {
        ::close(sockfd_);
        sockfd_ = -1;
    }

    retryLater();
}

void Connector::stopInLoop() {
    // 已经建立成功的连接由 TcpClient 持有，Connector 这里没有可清理的资源
    if (state_ != kConnecting) {
        return;
    }

    state_ = kDisconnected;

    releaseChannel();

    if (sockfd_ >= 0) {
        ::close(sockfd_);
        sockfd_ = -1;
    }
}

void Connector::releaseChannel() {
    if (!channel_) {
        return;
    }

    // 当前很可能正处于 Channel::handleEvent 的调用栈中：
    //   1. 先 disableAll + remove，保证后续不会再触发事件；
    //   2. 不能立即 delete Channel，否则 handleEvent 返回后还会访问成员；
    //   3. 把裸指针投递到 loop 队列，本轮事件处理结束后再 delete。
    Channel* ch = channel_.release();
    ch->disableAll();
    ch->remove();

    loop_->queueInLoop([ch]() { delete ch; });
}

void Connector::retryLater() {
    if (!retry_.load()) {
        return;
    }

    int delayMs = retryDelayMs_;
    retryDelayMs_ = std::min(retryDelayMs_ * 2, kMaxRetryDelayMs);

    // 使用 EventLoop 的定时器做延迟重试：
    // 回调捕获 shared_ptr，保证定时器触发前 Connector 不会被析构；
    // 如果期间 stop() 被调用，retry_ 为 false，回调里不会再发起连接。
    auto self = shared_from_this();
    loop_->runAfter(delayMs, [self]() {
        if (self->retry_.load()) {
            self->startInLoop();
        }
    });
}

