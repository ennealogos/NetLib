#include "Socket.h"
#include "InetAddress.h"
#include "Logger.h"

#include <unistd.h>
#include <cstring>
#include <netinet/tcp.h>

Socket::~Socket() {
    ::close(socketfd_);
}

void Socket::bindAddress(const InetAddress& localAddr) {
    if (::bind(socketfd_, (sockaddr*)localAddr.getSockAddr(), sizeof(sockaddr_in))) {
        LOG_FATAL << "bind socketfd: " << socketfd_ << "fialed!";
    }
}

void Socket::listen() {
    //1024 是 backlog (全连接队列长度)
    if (-1 == ::listen(socketfd_, 1024)) {//失败返回-1，并设置errno
        LOG_FATAL << "listen socketfd: " << socketfd_ << "failed!";
    } 
}
                                                                                                                                                                                                                                                                                                  
int Socket::accept(InetAddress* peerAddr) {
    sockaddr_in addr;
    socklen_t len = sizeof(addr);
    ::bzero(&addr, len);
    int connfd = ::accept4(socketfd_, (sockaddr*)&addr, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (connfd > 0) {
        peerAddr->setSockAddr(addr);
    }
    return connfd;
}

void Socket::shutdownWrite() {
    // 关闭写端，触发 TCP 半关闭，发送 FIN 包
    if (::shutdown(socketfd_, SHUT_WR) < 0) {
        LOG_ERROR << "socketfd: " << socketfd_ << " shutdown write error!";
    }
}

//设置socket状态
// 设置 TCP_NODELAY (禁用 Nagle 算法，降低延迟)
void Socket::setTcpNoDelay(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(socketfd_, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof(optval));
}

// 设置 SO_REUSEADDR (允许重启瞬间复用端口)
void Socket::setReuseAddr(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(socketfd_, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));
}

// 设置 SO_REUSEPORT (允许同端口多线程/进程)
void Socket::setReusePort(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(socketfd_, SOL_SOCKET, SO_REUSEPORT, &optval, sizeof(optval));
}

// 设置 SO_KEEPALIVE (心跳保活)
void Socket::setKeepAlive(bool on) {
    int optval = on ? 1 : 0;
    ::setsockopt(socketfd_, SOL_SOCKET, SO_KEEPALIVE, &optval, sizeof(optval));
}