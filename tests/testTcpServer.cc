#include "TcpServer.h"
#include "EventLoop.h"
#include "InetAddress.h"
#include "TcpConnection.h"
#include "Buffer.h"
#include "Logger.h"
#include "CurrentThread.h" // 用来打印线程ID

#include <string>
#include <functional>
#include <iostream>

using namespace std;
using namespace std::placeholders;

// EchoServer 类：这是用户基于你的网络库编写的业务类
class EchoServer
{
public:
    EchoServer(EventLoop *loop,
               const InetAddress &addr,
               const std::string &name)
        : server_(loop, addr, name)
        , loop_(loop)
    {
        // 注册回调函数
        server_.setConnectionCallback(
            std::bind(&EchoServer::onConnection, this, _1));
            
        server_.setMessageCallback(
            std::bind(&EchoServer::onMessage, this, _1, _2, _3));

        // 设置线程数量 (比如设置为 3，加上主线程共 4 个线程)
        server_.setThreadNum(3);
    }

    void start()
    {
        server_.start();
    }

private:
    // 连接建立或断开的回调
    void onConnection(const TcpConnectionPtr &conn)
    {
        if (conn->connected())
        {
            LOG_INFO << "Connection UP : " << conn->peerAddress().toIpPort().c_str();
        }
        else
        {
            LOG_INFO << "Connection DOWN : " << conn->peerAddress().toIpPort().c_str();
        }
    }

    // 可读写事件回调
    void onMessage(const TcpConnectionPtr &conn,
                   Buffer *buf,
                   Timestamp time)
    {
        // 接收数据
        std::string msg = buf->retrieveAllAsString();
        
        // 打印日志：重点观察 ThreadId，看看是不是在不同的 SubLoop 线程中处理的
        // 如果 setThreadNum(3)，你应该看到不同的 TID
        LOG_INFO << conn->name() << " echo " << msg.size() << " bytes, "
                 << "data received at " << time.toString()
                 << ", ThreadId: " << CurrentThread::tid();

        // 回显数据 (Echo)
        conn->send(msg);

        // 如果想测试关闭连接，可以约定一个命令，比如 "quit"
        // if (msg == "quit\n") conn->shutdown(); 
    }

    TcpServer server_;
    EventLoop *loop_;
};

int main()
{
    // 主线程 Loop
    EventLoop loop;
    
    // 监听地址 (0.0.0.0:8000)
    InetAddress addr(8000);
    
    // 创建服务器
    EchoServer server(&loop, addr, "EchoServer-01");
    
    // 启动服务器
    server.start(); 
    
    // 开启主循环
    loop.loop(); 

    return 0;
}