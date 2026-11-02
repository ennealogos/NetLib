#include "TcpConnection.h"
#include "Socket.h"
#include "Channel.h"
#include "Logger.h"
#include "EventLoop.h"

#include <unistd.h>
#include <cstring>

TcpConnection::TcpConnection(EventLoop* loop, 
                    const std::string& name, 
                    int socketfd, 
                    const InetAddress& localAddr,
                    const InetAddress& peerAddr)
: loop_(loop)
, name_(name)
, reading(true)
, socket_(new Socket(socketfd))
, channel_(new Channel(loop, socketfd))
, localAddr_(localAddr)
, peerAddr_(peerAddr)
, highWaterMark_(64 * 1024 * 1024) //64M
{
    //为Channel置回调函数
    channel_->setReadCallback(std::bind(&TcpConnection::handleRead, this, std::placeholders::_1));
    channel_->setWriteCallback(std::bind(&TcpConnection::handleWrite, this));
    channel_->setCloseCallback(std::bind(&TcpConnection::handleClose, this));
    channel_->setErrorCallback(std::bind(&TcpConnection::handleError, this));

    LOG_DEBUG << "TcpConnection::ctor [" << name_.c_str() << "] " << "at fd=" << socket_->fd();
    socket_->setKeepAlive(true);
}

TcpConnection::~TcpConnection() {
    LOG_DEBUG << "TcpConnection::dctor [" 
            << name_.c_str() << "] " 
            << "at fd=" << socket_->fd() 
            << " state=" << state_;
}

//开放给用户的接口
void TcpConnection::send(const std::string& buf) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(buf.c_str(), buf.size());
        }
        else {
            loop_->runInLoop(std::bind(&TcpConnection::sendInLoop, this, buf.c_str(), buf.size()));
        }
    }
}

void TcpConnection::send(const void* data, size_t len) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(data, len);
        }
        else {
            loop_->runInLoop(std::bind(&TcpConnection::sendInLoop, this, data, len));
        }
    }
}

void TcpConnection::send(Buffer* buf) {
    if (state_ == kConnected) {
        std::string data = buf->retrieveAllAsString();
        send(data);
    }
}

//具体执行数据发送的函数，应用写得快，内核发送数据较慢，需要先写入缓冲区，并且设置了水位值
void TcpConnection::sendInLoop(const void* data, size_t len) {
    ssize_t numWrote = 0; //成功写入的数据长度
    size_t remaining = len;
    bool faultError = false;

    //该连接已经调用shutdown()断开了连接
    if (state_ == kDisconnected) {
        LOG_ERROR << "disconnected! give up send.";
    }

    //channel感兴趣事件中没有写事件且缓冲区没有待发送数据
    if (!channel_->isWriting() && outputBuffer_.readableBytes() == 0) {
        numWrote = ::write(channel_->fd(), data, len);

        if (numWrote >= 0) {
            //写入成功
            remaining = len - numWrote;
            if (remaining == 0 && writeCompleteCallback_) {
                //全部发送完成，不必再为channel_设置epollout事件
                //将写完成回调放入pendingFunctors_中排队
                loop_->queueInLoop(std::bind(&TcpConnection::writeCompleteCallback_, shared_from_this()));
            }
        }
    }
    else {//numWrote < 0
        numWrote = 0; //复位
        //EWOULDBLOCK表示非阻塞情况下没有数据后的正常返回，相当于EAGAIN
        if (errno != EWOULDBLOCK) {
            LOG_ERROR << __FUNCTION__;
            if (errno == EPIPE || errno == ECONNRESET) {
                faultError = true;
            }
        }
    }

    //说明这次发送没有全部发送出去，需要将剩余数据放入output缓冲区
    //然后再epoll中给channel注册EPOLLOUT事件，当poller发现内核的tcp发送缓冲区中有空位就会通知channel
    //loop会调用channel对应的WriteEventCallback，实际上就是TcpConnection的handleWrite()

    if (!faultError && remaining > 0) {
        //目前outputBuffer_中已用的缓冲区长度，即已存在数据的长度
        size_t oldLen = outputBuffer_.readableBytes();

        //若已存在的数据加上需要放入缓冲区的数据超过了水位线，且已存在数据并未达到水位线，且水位线回调存在
        if (oldLen + remaining > highWaterMark_ && oldLen < highWaterMark_ && highWaterMarkCallback_) {
            //操作在高水位线回调中处理，先将回调放入loop待处理回调队列中
            loop_->queueInLoop(std::bind(highWaterMarkCallback_, shared_from_this(), remaining+oldLen));
        }
        //将剩余数据放入缓冲区
        outputBuffer_.append((char*)data+numWrote, remaining);
        if (!channel_->isWriting()){ //channel感兴趣事件中没有写事件，那么注册它
            //在poller中注册写事件
            channel_->enableWriting();
        }
    }

}

void TcpConnection::shutdown() {
    if (state_ == kConnected) {
        setState(kDisconnecting);
        //主动尝试执行回调
        loop_->runInLoop(std::bind(&TcpConnection::shutdownInLoop, this));
    }
}

void TcpConnection::forceClose() {
    if (state_ == kConnected || state_ == kDisconnecting) {
        setState(kDisconnecting);
        loop_->queueInLoop([self = shared_from_this()]() {
            self->handleClose();
        });
    }
}

void TcpConnection::shutdownInLoop() {
    if (!channel_->isWriting()) { //channel已经没有在监听写事件，说明缓存中的数据都发送完毕
        socket_->shutdownWrite(); //关闭写
    }
}

//连接建立
void TcpConnection::connectionEstablished() {
    setState(kConnected);
    channel_->tie(shared_from_this()); //绑定
    channel_->enableReading(); //注册EPOLLIN读事件
    connectionCallback_(shared_from_this());//执行新连接回调
}

//连接销毁
void TcpConnection::connectionDestroyed() {
    if (state_ == kConnected) {
        setState(kDisconnected);
        channel_->disableAll(); //将channel监听的事件从poller中删除
        connectionCallback_(shared_from_this());
    }
    channel_->remove(); //从poller中删除channe
}

//读回调
void TcpConnection::handleRead(Timestamp receiveTime) {
    int savedErrno = 0;
    ssize_t num = inputBuffer_.readFd(channel_->fd(), &savedErrno);

    if (num > 0) {//有数据到达  
        //调用用户传入的回调操作
        messageCallback_(shared_from_this(), &inputBuffer_, receiveTime);
    } 
    else if (num == 0) { //客户端断开
        handleClose();
    }
    else { //出错了
        errno = savedErrno;
        LOG_ERROR << __FUNCTION__;
        handleError();
    }
}

//写回调
void TcpConnection::handleWrite() {
    if (channel_->isWriting()) {
        int savedErrno = 0;
        ssize_t num = outputBuffer_.writeFd(channel_->fd(), &savedErrno);

        if (num > 0) {
            //从outputBuffer中读取了数据，向后移动读指针
            outputBuffer_.retrieve(num);
            if (outputBuffer_.readableBytes() == 0) { //缓存中所有数据都已经读完
                channel_->disableWriting(); //不必再监听内核缓冲区是否有空间
                if (writeCompleteCallback_) {
                    loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
                }
                if (state_ == kDisconnecting) { //该连接已经调用了shutdown()
                    shutdownInLoop(); //关闭连接（关闭socket的写）
                }
            }
        }
        else {//写入失败
            LOG_ERROR << __FUNCTION__;
        }
    } //isWriting
    else {//channel并非监听写事件，连接已经断开
        LOG_ERROR << "TcpConnection fd=" << channel_->fd() << " is down, no more writing!";
    }
}

void TcpConnection::handleClose() {
    LOG_INFO << __FUNCTION__ << " fd=" << channel_->fd() << " state=" << state_;
    setState(kDisconnected);
    channel_->disableAll();

    TcpConnectionPtr connPtr(shared_from_this());
    //执行连接关闭回调
    connectionCallback_(connPtr);
    //执行TcpServer中的removeConnection方法
    closeCallback_(connPtr);
}

void TcpConnection::handleError() {
    int optval;
    socklen_t optlen = sizeof(optval);
    int err = 0;
    /*
        在非阻塞网络中，有些错误不会通过系统调用的返回值来体现，这些错误会被内核暂存在socket的内部状态中
        SO_ERROR：这是一个 Socket 选项，用于获取并清除Socket上待处理的错误代码。
        如果不调用它，错误状态可能会一直保留。
        调用它之后，optval 就会被填入具体的错误码（如 ECONNREFUSED, ETIMEDOUT, EPIPE 等）。
    */
    if(::getsockopt(channel_->fd(), SOL_SOCKET, SO_ERROR, &optval, &optlen) < 0) {//系统调用出错
        err = errno;
    }
    else {//系统调用成功
        err = optval;
    }
    LOG_ERROR << __FUNCTION__ << " name:" << name_ << " - SO_ERROR:" << err;
}
