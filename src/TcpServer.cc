#include "TcpServer.h"
#include "Logger.h"

#include <cstring>

TcpServer::TcpServer(EventLoop* loop, 
                     const InetAddress& listenAddr, 
                     const std::string& name, 
                     Option option)
: baseLoop_(loop)
, name_(name)
, ipPort_(listenAddr.toIpPort())
, acceptor_(new Acceptor(loop, listenAddr, option == kReusePort))
, threadPool_(new EventLoopThreadPool(loop, name))
, started_(0)
, nextConnId_(1)
{
    //当acceptor监听到新连接时，需要调用对应channel的读回调，即acceptor的handleRead。
    //在该函数中会调用TcpServer传入的newConnection
    acceptor_->setNewConnectionCallback(std::bind(&TcpServer::newConnection, this,
                                        std::placeholders::_1, std::placeholders::_2));
}

TcpServer::~TcpServer() {
    for (auto item : connections_) {
        TcpConnectionPtr conn(item.second);
        item.second.reset(); //当前指针置为nullptr，原资源的引用计数减一
        //销毁连接
        conn->getLoop()->runInLoop(std::bind(&TcpConnection::connectionDestroyed, conn));
    }
}

//设置子线程数
void TcpServer::setThreadNum(int num) {
    threadPool_->setThreadNum(num);
}

//开启监听
void TcpServer::start() {
    //防止被多次start
    if (started_++ == 0) {
        //启动线程池
        threadPool_->start(threadInitCallback_);
        //开启监听
        baseLoop_->runInLoop(std::bind(&Acceptor::listen, acceptor_.get()));//获取原始指针来绑定
    }
}

// 传递给Accepter 调用
void TcpServer::newConnection(int socketfd, const InetAddress& peerAddr) {
    //选择一个EventLoop管理该连接对应的channel
    EventLoop* subLoop = threadPool_->getNextLoop();
    
    //拼接连接名
    char buf[64] = {0};
    snprintf(buf, sizeof(buf), "-%s#%d", ipPort_.c_str(), nextConnId_);
    ++nextConnId_;
    std::string connName = name_ + buf;

    LOG_INFO << __FUNCTION__ << "[" << name_ << "]" << " - new connection [" << connName << "]"
        << " from " << peerAddr.toIpPort();

    //通过fd获取socket对应的本地ip与端口
    sockaddr_in localAddr;
    ::memset(&localAddr, 0,sizeof(localAddr));
    socklen_t localAddrLen = sizeof(localAddr);
    if (::getsockname(socketfd, (sockaddr*)&localAddr, &localAddrLen) < 0) {
        LOG_ERROR << "sockets::getLocalAddr";
    }

    //将建立起的连接封装在TcpConnection中
    InetAddress localAddrInet(localAddr);
    // Socket 和 Channel 由TcpConnection 构造函数创建
    TcpConnectionPtr conn (new TcpConnection(subLoop, connName, socketfd, localAddrInet, peerAddr));
    //记录到server资源管理器中
    connections_[connName] = conn;

    //将用户设置的回调传给该连接
    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);
    //设置连接关闭回调
    conn->setColseCallback(std::bind(&TcpServer::removeConnection, this, std::placeholders::_1));
    //连接已建立。
    //执行连接建立回调：更改连接状态为kConnected，绑定channel到该连接，打开channel的读事件监听，执行设置给conn的ConnectionCallback
    subLoop->runInLoop(std::bind(&TcpConnection::connectionEstablished, conn));
}

//对外接口
void TcpServer::removeConnection(const TcpConnectionPtr& conn) {
    baseLoop_->runInLoop(std::bind(&TcpServer::removeConnectionInLoop, this, conn));
}
//保证在主线中执行
void TcpServer::removeConnectionInLoop(const TcpConnectionPtr& conn) {
    LOG_INFO << __FUNCTION__ << "[" << name_ << "]" << " - connection [" << conn->name() << ']';
    //从server的资源管理器中移除
    connections_.erase(conn->name());
    //拿到该连接所在的loop
    EventLoop* subLoop = conn->getLoop();

    /*  
    将设置好的连接销毁回调加入队列中
    该回调会：设置连接状态为kDisconnected，
    关闭channel监听事件，调用连接建立回调，让其执行对应状态的部分，将channel从poller中移除
    */
    subLoop->queueInLoop(std::bind(&TcpConnection::connectionDestroyed, conn));
}

