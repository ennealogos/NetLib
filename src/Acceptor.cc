#include "Acceptor.h"
#include "Logger.h"
#include "InetAddress.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>

static int creatNonblockingSocket() {
    int socketfd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
    if (socketfd < 0) {
        LOG_FATAL << __FILE__ << ":" 
                  << __FUNCTION__ << ":" 
                  << __LINE__ << " listen socket create err: " 
                  << errno;
    }
    return socketfd;
}

Acceptor::Acceptor(EventLoop* loop, const InetAddress& addr, bool reusePort)
: loop_(loop)
, acceptSocket_(creatNonblockingSocket())
, acceptChannel_(loop, acceptSocket_.fd())
, listening_(false)
, idleFd_(::open("/dev/null", O_RDONLY | O_CLOEXEC)){
    acceptSocket_.setReuseAddr(true);
    acceptSocket_.setReusePort(true);
    acceptSocket_.bindAddress(addr);

    //如果监听到新连接：accept() => connfd => 打包成Channel => 唤醒subLoop
    //对于监听socket：注册acceptChannel到poller，baseloop中的poll监听到新连接，调用acceptChannel_的handleRead
    acceptChannel_.setReadCallback(std::bind(&Acceptor::handleRead, this));
}

Acceptor::~Acceptor() {
    acceptChannel_.disableAll(); // 屏蔽所有监听事件
    acceptChannel_.remove(); // 从 epoll 中移除监听socket
}

void Acceptor::listen() {
    listening_ = true;
    acceptSocket_.listen();
    acceptChannel_.enableReading();
}

void Acceptor::handleRead() {
    InetAddress peerAddr;
    int connfd = acceptSocket_.accept(&peerAddr);
    if (connfd > 0) {
        if (newConnectionCallback_) {
            newConnectionCallback_(connfd, peerAddr); // TcpServer 的 newConnectionCallback()
        }
        else {
            ::close(connfd);
        }
    }
    else {
        LOG_ERROR << __FILE__ << ":"
                  << __FUNCTION__ << ":"
                  << __LINE__ << " accept error: "
                  << errno;
        if (errno == EMFILE) { //打开的文件描述符达到了上限
            ::close(idleFd_); //关闭空文件
            //拿出导致死循环的连接
            idleFd_ = ::accept(acceptSocket_.fd(), NULL, NULL);
            //直接关闭连接
            ::close(idleFd_);
            //重新占住该描述符
            idleFd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
            LOG_ERROR << __FILE__ << ":"
                      << __FUNCTION__ <<":"
                      << __LINE__ << " socketfd reached limit!";
        }
    }
}