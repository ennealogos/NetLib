#include "TcpClient.h"

#include "Connector.h"
#include "EventLoop.h"
#include "Logger.h"
#include "TcpConnection.h"

#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <utility>

TcpClient::TcpClient(EventLoop* loop, const InetAddress& serverAddr, const std::string& name)
    : loop_(loop),
      serverAddr_(serverAddr),
      name_(name),
      connector_(std::make_shared<Connector>(loop, serverAddr)) {}

TcpClient::~TcpClient() {
    // 先停止 Connector 的自动重试（retry_ 会被同步置 false），
    // 避免 TcpClient 销毁后 Connector 还在后台反复拨号。
    connector_->stop();

    TcpConnectionPtr conn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn = std::move(connection_);
    }

    // 交给连接所属的 loop 销毁
    if (conn) {
        conn->getLoop()->runInLoop([conn]() { conn->connectionDestroyed(); });
    }
}

void TcpClient::connect() {
    // TcpClient 必须由 shared_ptr 管理，否则这里会抛 bad_weak_ptr
    auto self = shared_from_this();
    std::weak_ptr<TcpClient> weakSelf = self;

    // Connector 只负责建立连接；使用 weak_ptr 避免 TcpClient 和 Connector 互相持有。
    connector_->setNewConnectionCallback(
        [weakSelf](int sockfd, const InetAddress& peerAddr) {
            if (auto client = weakSelf.lock()) {
                client->newConnection(sockfd, peerAddr);
            } else {
                // 客户端已经销毁，没人接管 fd，直接关闭
                ::close(sockfd);
            }
        });

    loop_->runInLoop([self]() { self->connectInLoop(); });
}

void TcpClient::disconnect() {
    auto self = shared_from_this();
    loop_->runInLoop([self]() { self->disconnectInLoop(); });
}

void TcpClient::stop() {
    auto self = shared_from_this();
    loop_->runInLoop([self]() {
        self->retry_ = false;
        self->disconnectInLoop();
    });
}

void TcpClient::connectInLoop() {
    if (getConnection()) {
        return;  // 已有连接，避免重复拨号
    }

    retry_ = true;
    connector_->start();
}

void TcpClient::disconnectInLoop() {
    retry_ = false;

    TcpConnectionPtr conn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn = connection_;
    }

    if (conn) {
        // 触发 TcpConnection 的关闭流程 -> closeCallback -> removeConnection
        conn->shutdown();
    } else {
        // 连接还在建立中，直接让 Connector 停下来
        connector_->stop();
    }
}

void TcpClient::newConnection(int sockfd, const InetAddress& peerAddr) {
    // 通过 fd 反查本地地址（与服务端 TcpServer 的做法一致）
    sockaddr_in localAddr {};
    socklen_t addrLen = sizeof(localAddr);
    if (::getsockname(sockfd, reinterpret_cast<sockaddr*>(&localAddr), &addrLen) < 0) {
        LOG_ERROR << "TcpClient::newConnection - getsockname failed, errno=" << errno;
    }

    std::string connName =
        name_ + "-" + serverAddr_.toIpPort() + "#" + std::to_string(++nextConnId_);

    TcpConnectionPtr conn(
        new TcpConnection(loop_, connName, sockfd, InetAddress(localAddr), peerAddr));

    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);

    // close 回调里用 weak_ptr，避免 TcpClient -> TcpConnection -> lambda -> TcpClient 形成引用环
    std::weak_ptr<TcpClient> weakSelf = shared_from_this();
    conn->setColseCallback([weakSelf](const TcpConnectionPtr& c) {
        if (auto self = weakSelf.lock()) {
            self->removeConnection(c);
        }
    });

    {
        std::lock_guard<std::mutex> lock(mutex_);
        connection_ = conn;
    }

    // 在连接所属的 loop 中完成建立流程（绑定 Channel、开启读事件、回调用户）
    conn->getLoop()->runInLoop([conn]() { conn->connectionEstablished(); });
}

void TcpClient::removeConnection(const TcpConnectionPtr& conn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connection_ == conn) {
            connection_.reset();
        }
    }

    // 在连接所属的 loop 中完成销毁（从 poller 摘除 Channel）
    conn->getLoop()->queueInLoop([conn]() { conn->connectionDestroyed(); });

    // 如果不是主动 stop/disconnect，则自动重连
    if (retry_) {
        connector_->restart();
    }
}

TcpConnectionPtr TcpClient::getConnection() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return connection_;
}
