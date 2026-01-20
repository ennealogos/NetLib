#include <iostream>
#include <string>
#include <assert.h>
#include <fcntl.h> // for open
#include <unistd.h> // for close, write
#include <sys/uio.h> // for iovec

#include "Buffer.h"
#include "Logger.h"

void printBufferStatus(const std::string& tag, Buffer& buf) {
    std::cout << "[" << tag << "] "
              << "Readable: " << buf.readableBytes() 
              << ", Writable: " << buf.writableBytes() 
              << ", Prepend: " << buf.prependableBytes() 
              << std::endl;
}

int main() {
    std::cout << "=== Test 1: Basic Append & Retrieve ===" << std::endl;
    {
        Buffer buf;
        printBufferStatus("Init", buf);
        
        // 1. 写入数据
        std::string msg = "Hello Muduo!";
        buf.append(msg.c_str(), msg.size());
        printBufferStatus("After Append 'Hello Muduo!'", buf);
        
        assert(buf.readableBytes() == msg.size());
        assert(buf.writableBytes() == Buffer::kInitialSize - msg.size());

        // 2. 读取部分数据
        std::string s1 = buf.retrieveAsString(5); // Read "Hello"
        std::cout << "Read(5): " << s1 << std::endl;
        assert(s1 == "Hello");
        printBufferStatus("After Retrieve(5)", buf);

        // 3. 读取剩余数据
        std::string s2 = buf.retrieveAllAsString(); // Read " Muduo!"
        std::cout << "Read(All): " << s2 << std::endl;
        assert(s2 == " Muduo!");
        printBufferStatus("After RetrieveAll", buf);
        
        assert(buf.readableBytes() == 0);
        assert(buf.writableBytes() == Buffer::kInitialSize); // 应该重置回初始状态
    }

    std::cout << "\n=== Test 2: Auto Growth (Resize) ===" << std::endl;
    {
        Buffer buf;
        // 写入比初始大小(1024)更多的数据
        std::string longStr(2000, 'x'); // 2000个'x'
        buf.append(longStr.c_str(), longStr.size());
        
        printBufferStatus("After Append 2000 bytes", buf);
        
        assert(buf.readableBytes() == 2000);
        // 验证确实扩容了
        assert(buf.writableBytes() + buf.readableBytes() + buf.prependableBytes() >= 2000);
        
        buf.retrieveAll();
        printBufferStatus("After RetrieveAll", buf);
    }

    std::cout << "\n=== Test 3: Internal Move (Memory Compaction) ===" << std::endl;
    {
        Buffer buf;
        
        // 1. 先填满一部分
        std::string yyy(800, 'y');
        buf.append(yyy.c_str(), yyy.size()); 
        printBufferStatus("Append 800", buf); // r:800, w:224 (假设初始1024)

        // 2. 读走一部分，制造头部空闲 (Prependable)
        buf.retrieve(500);
        printBufferStatus("Retrieve 500", buf); // r:300, w:224, prepend: 508 (8+500)
        
        // 此时状态：
        // [Prepend(8+500) | Content(300) | Writable(224)]
        
        // 3. 再次写入数据，大小超过 Writable，但小于 Writable + Prepend
        // 我们写 300 字节。此时 Writable(224) 不够，但加上 Prepend(508) 是够的。
        // Buffer 应该做的是：把中间的 Content 移到最前面，而不是 resize。
        std::string zzz(300, 'z');
        buf.append(zzz.c_str(), zzz.size());
        printBufferStatus("Append 300 (Trigger Move)", buf);

        assert(buf.readableBytes() == 600); // 300(剩的y) + 300(新z)
        // 这一步验证并没有发生大的扩容（根据实现细节可能略有不同，重点是它没崩溃且数据对了）
    }

    std::cout << "\n=== Test 4: readFd (Scatter Read / Extrabuf) ===" << std::endl;
    {
        Buffer buf;
        
        // 使用 iovec 模拟 readFd 的行为（或者直接调用 readFd，如果实现了）
        // 这里我们需要创建一个真实的 fd 来读取
        int pipefd[2];
        if (::pipe(pipefd) == -1) {
            perror("pipe");
            return 1;
        }
        
        // 向管道写端写入大量数据 (5000字节)，超过 Buffer 初始大小
        std::string data(5000, 'A');
        ::write(pipefd[1], data.c_str(), data.size());
        
        int savedErrno = 0;
        // 调用 Buffer 的核心 IO 方法
        ssize_t n = buf.readFd(pipefd[0], &savedErrno);
        
        std::cout << "readFd read bytes: " << n << std::endl;
        printBufferStatus("After readFd", buf);
        
        if (n != 5000) {
            std::cerr << "Error: Expected 5000 bytes, got " << n << ", errno=" << savedErrno << std::endl;
        }
        
        assert(n == 5000);
        assert(buf.readableBytes() == 5000);
        
        ::close(pipefd[0]);
        ::close(pipefd[1]);
    }

    std::cout << "\nALL TESTS PASSED!" << std::endl;
    return 0;
}