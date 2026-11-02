// TcpClient 测试：
//   1. 在独立线程启动 EchoServer；
//   2. TcpClient 连接、发送 "hello"、收到回显；
//   3. 超时保护，3 秒未完成则失败。
#include <iostream>
#include <memory>
#include <string>

#include "Buffer.h"
#include "EventLoop.h"
#include "EventLoopThread.h"
#include "InetAddress.h"
#include "Logger.h"
#include "TcpClient.h"
#include "TcpConnection.h"
#include "TcpServer.h"

int main() {
    const uint16_t port = 19090;

    // ---------------- Echo Server（独立线程） ----------------
    EventLoopThread serverThread;
    EventLoop* serverLoop = serverThread.startLoop();

    TcpServer server(serverLoop, InetAddress(port, "127.0.0.1"), "EchoServer");
    server.setConnectionCallback([](const TcpConnectionPtr& conn) {
        LOG_INFO << "server: connection " << (conn->connected() ? "UP" : "DOWN");
    });
    server.setMessageCallback([](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
        std::string msg = buf->retrieveAllAsString();
        LOG_INFO << "server: echo " << msg.size() << " bytes";
        conn->send(msg);
    });
    server.start();

    // ---------------- TcpClient（主线程） ----------------
    EventLoop clientLoop;
    auto client = std::make_shared<TcpClient>(
        &clientLoop, InetAddress(port, "127.0.0.1"), "EchoClient");

    bool gotEcho = false;

    client->setConnectionCallback([&](const TcpConnectionPtr& conn) {
        if (conn->connected()) {
            LOG_INFO << "client: connected";
            conn->send("hello");
        } else {
            LOG_INFO << "client: disconnected";
        }
    });

    client->setMessageCallback([&](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
        std::string msg = buf->retrieveAllAsString();
        LOG_INFO << "client: received [" << msg << "]";

        if (msg == "hello") {
            gotEcho = true;
            client->stop();
            clientLoop.quit();
        }
    });

    // 超时保护
    clientLoop.runAfter(3000, [&]() {
        std::cerr << "TcpClient test TIMEOUT" << std::endl;
        client->stop();
        clientLoop.quit();
    });

    client->connect();
    clientLoop.loop();

    if (!gotEcho) {
        std::cerr << "TcpClient test FAILED" << std::endl;
        return 1;
    }

    std::cout << "TcpClient test PASSED" << std::endl;
    return 0;
}
