#include "Socket.h"
#include "InetAddress.h"
#include "Logger.h"

#include <unistd.h>
#include <cstring>
#include <netinet/tcp.h>

Socket::~Socket() {
    ::close(socketfd_);
}

// sockaddr结构体是专用来传递 sockaddr_in 的
// 他不关心连接的具体细节，只关心地址所属的协议族
/*
_in后缀是互联网络(internet)的缩写,而不是输入(input)的缩写
struct in_addr {
    uint32_t s_addr;  // 4字节
};
struct sockaddr_in {
	uint16_t sin_family; // 2字节，协议族，一般都是 AF_INET
	uint16_t sin_port;   // 2字节，端口号，网络字节序（大端）
	struct in_addr sin_addr;   // 4字节，IP 地址
	unsigned char sin_zero[8];  // 8字节，填充字节，用于对齐
};
struct sockaddr {
	uint16_t sa_family; // 2字节，协议族
	char sa_data[14]; // 14 字节
};
这两个结构体都是16字节，这种做法是c语言模拟多态的手法
*/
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

//接收新连接，新连接的socket文件描述符通过返回值返回，对端的ip地址和端口存储在peerAddr返回
int Socket::accept(InetAddress* peerAddr) {
    sockaddr_in addr;
    socklen_t len = sizeof(addr);
    ::bzero(&addr, len);
    int connfd = ::accept4(socketfd_, (sockaddr*)&addr, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (connfd > 0) {
        peerAddr->setSockAddr(addr);//将accept4返回对端ip和端口号存放在peerAddr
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