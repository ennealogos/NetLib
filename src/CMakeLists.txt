# 将当前目录下的所有源文件存入SRC_LIST
#aux_source_directory(. SRC_LIST)
set(SRC_LIST CountDownLatch.cc
             CurrentThread.cc
             Logger.cc
             Thread.cc
             Timestamp.cc
             Channel.cc
             Poller.cc
             newDefaultPoller.cc
             EPollPoller.cc
             PollPoller.cc
             EventLoop.cc
             InetAddress.cc
             Socket.cc
             Acceptor.cc
             Connector.cc
             Buffer.cc
             EventLoopThread.cc
             EventLoopThreadPool.cc
             TcpConnection.cc
             TcpServer.cc
             TcpClient.cc
             TimerQueue.cc)

# 生成静态库
add_library(netlib ${SRC_LIST})