#pragma once

#include "noncopyable.h"
//封装socket，构造时持有socketfd，析构时close(socketfd)
class InetAddress;

class Socket: noncopyable {
public:
    explicit Socket(int socketfd): socketfd_(socketfd) {}
    ~Socket();

    //绑定地址与端口，监听socket，接收新连接
    void bindAddress(const InetAddress& localAddr);
    void listen();
    int accept(InetAddress* peerAddr);
    int fd() const { return socketfd_; }

    //半关闭状态，只能读不能写
    void shutdownWrite();

    //设置socket状态
    void setTcpNoDelay(bool on);// 设置 TCP_NODELAY (禁用 Nagle 算法，降低延迟)
    void setReuseAddr(bool on); // 设置 SO_REUSEADDR (允许重启瞬间复用端口)
    void setReusePort(bool on); // 设置 SO_REUSEPORT (允许同端口多线程/进程)
    void setKeepAlive(bool on); // 设置 SO_KEEPALIVE (心跳保活)

private:
    const int socketfd_;
};