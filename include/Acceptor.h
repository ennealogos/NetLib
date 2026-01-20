#pragma once

#include "noncopyable.h"
#include "Socket.h"
#include "Channel.h"

class EventLoop;
class InetAddress;
class Socket;

class Acceptor: noncopyable {
public:
    using newConnectionCallback = std::function<void(int , const InetAddress&)>;

    Acceptor(EventLoop* loop, const InetAddress& addr, bool reusePort);
    ~Acceptor();

    //设置新连接的处理回调
    void setNewConnectionCallback(const newConnectionCallback& cb) {newConnectionCallback_ = cb; }
    //查看是否在监听
    bool listening() const { return listening_; }
    //启动监听
    void listen();

private:
    void handleRead();

    EventLoop* loop_; //所有者EventLoop
    Socket acceptSocket_; //专用于接收新连接的socket
    Channel acceptChannel_; //专门监听是否有新连接的Channel
    newConnectionCallback newConnectionCallback_; //处理建立好的新连接的回调
    bool listening_; //是否在监听防止重复启动监听

    //当打开的文件描述符达到最大值后，新连接来时，accept虽然失败，但是事件仍在内核队列中，
    //在LT模式下epoll会一直触发通知，陷入死循环，通过idFd_先打开一个空文件，占有一个描述符
    //当错误出现时，可以通过该描述符取出队列中的连接
    int idleFd_;
};