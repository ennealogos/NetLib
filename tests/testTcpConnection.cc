#include "TcpConnection.h"
#include "EventLoop.h"
#include "InetAddress.h"
#include "Buffer.h"
#include "Timestamp.h"
#include "Logger.h"

#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <memory>
#include <string.h>
#include <thread>

// 模拟客户端行为的辅助函数
void simulateClient(int sockfd) {
    const char* msg = "Hello from Client!";
    ::write(sockfd, msg, strlen(msg));
    std::cout << "[Client] Sent: " << msg << std::endl;

    char buf[1024] = {0};
    // 稍微延迟一下，等待 Server 回复
    usleep(100000); 
    ssize_t n = ::read(sockfd, buf, sizeof(buf));
    if (n > 0) {
        std::cout << "[Client] Received " << n << " bytes: " << buf << std::endl;
    } else {
        std::cout << "[Client] Read nothing or error." << std::endl;
    }
}

int main() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建一对互连的 socket (socketpair)
    // socks[0] 模拟 Server 端拿到的 fd
    // socks[1] 模拟 Client 端
    int socks[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, socks) < 0) {
        perror("socketpair");
        return 1;
    }

    // 3. 准备 IP 地址信息 (假装是 127.0.0.1)
    InetAddress localAddr(1234);
    InetAddress peerAddr(5678);

    // 4. 创建 TcpConnection 对象
    // 注意：必须使用 shared_ptr，因为它继承了 enable_shared_from_this
    TcpConnectionPtr conn = std::make_shared<TcpConnection>(
                                &loop, 
                                "TestConn", 
                                socks[0], // 把 socks[0] 交给 TcpConnection 管理
                                localAddr, 
                                peerAddr);

    // 5. 设置连接建立/断开的回调
    conn->setConnectionCallback([](const TcpConnectionPtr& conn) {
        if (conn->connected()) {
            std::cout << "[Server] Connection ESTABLISHED: " << conn->name() << std::endl;
        } else {
            std::cout << "[Server] Connection DESTROYED: " << conn->name() << std::endl;
        }
    });

    // 6. 设置收到消息的回调 (Echo 业务：收到啥发回啥)
    conn->setMessageCallback([](const TcpConnectionPtr& conn, Buffer* buf, Timestamp time) {
        std::string msg = buf->retrieveAllAsString();
        std::cout << "[Server] Received " << msg.size() << " bytes at " 
                  << time.toString() << ": " << msg << std::endl;
        
        // 测试 send：把收到的数据发回去
        conn->send("Server Echo: " + msg);
        
        // 测试 shutdown：发完数据后请求关闭连接
        // conn->shutdown(); 
    });

    // 7. 手动调用 connectionEstablished (正常是由 TcpServer 调用的)
    // 这会将 Channel 注册到 Poller 中
    conn->connectionEstablished();

    // 8. 启动一个线程来模拟 Client
    std::thread clientThread([&]() {
        simulateClient(socks[1]); // 在新线程里发和收
    });

    // 9. 启动 Loop (同时在另一个线程里设置退出)
    std::thread loopKiller([&loop](){
        sleep(2);
        std::cout << "--- Test Finished, quitting loop ---" << std::endl;
        loop.quit();
    });

    std::cout << "Loop starting..." << std::endl;
    loop.loop(); // 主线程在这里死循环处理 Server 事件

    // 10. 清理
    conn->connectionDestroyed();
    
    if (clientThread.joinable()) clientThread.join(); // 等待客户端线程结束
    if (loopKiller.joinable()) loopKiller.join();
    
    ::close(socks[1]);
    return 0;
}