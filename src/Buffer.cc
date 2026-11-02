#include "Buffer.h"

#include <sys/uio.h>
#include <unistd.h>

/*
ssize_t readv(int fd, const struct iovec *iov, int iovcnt);
称为向量 IO（或称 scatter/gather IO），它可以将传入的缓冲区数组当作一块连续的虚拟内存处理，将数据自动分段读取到各个数组元素指定的缓冲区中
它允许传入的多个缓冲区的地址不连续（单个缓冲区内需要连续），按顺序依次将数据填充到各个缓冲区中，并且是在一次系统调用中完成。
对于传统的线性 IO read() 系统调用，可以节省系统调用次数，并且有利于对数据的结构化处理。
*/

//从fd中读取的数据不知其大小，但是缓存有限，当缓存占用完了就读取到临时的栈缓存中
ssize_t Buffer::readFd(int fd, int* saveErrrno) {
    /*
        muduo 使用水平触发，即使一次readv 将 buffer 和 extraBuffer 读满也没事,
        epoll 会一直触发可读事件，读不完的内容会留存在内核缓冲区中
    */
    char extraBuffer[65536] = {0}; // 临时栈缓存 64KB
    struct iovec vec[2];
    size_t writable = writableBytes(); // 缓存可写入的字节数

    /*
        struct iovec {
        void  *iov_base; // 缓冲区起始地址
        size_t iov_len;  // 缓冲区长度
        };
    */

    //一个记录写指针与缓存大小，另一个记录栈缓存指针及其大小
    vec[0].iov_base = begin() + writerIndex_;
    vec[0].iov_len = writable;
    vec[1].iov_base = extraBuffer;
    vec[1].iov_len = sizeof(extraBuffer);

    //如果缓存剩余空间太小（小于临时的栈缓存），就启用两块缓存（缓存和栈缓存）
    const int iovcnt = (writable < sizeof(extraBuffer)) ? 2 : 1;
    //readv用于读取数据到多块缓存区，缓存区地址与大小存在数组vec中，iovcnt指示使用前iovcnt块缓存
    const ssize_t num = ::readv(fd, vec, iovcnt);

    if (num < 0) {
        *saveErrrno = errno;
    }
    else if (num < writable) { //Buffer的空间已经够用
        writerIndex_ += num;
    }
    else { // Buffer空间不够用，对Buffer扩容，将extraBuffer中的数据搬到Buffer中
        writerIndex_ = buffer_.size();
        append(extraBuffer, num - writable);
    }
    return num;
}

//将Buffer中的数据读取出来然后写入到fd中
ssize_t Buffer::writeFd(int fd, int* saveErrno){
    int num = ::write(fd, peek(),readableBytes());
    if (num < 0) {
        *saveErrno = errno;
    }
    return num;
}