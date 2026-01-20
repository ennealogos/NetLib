#include "Buffer.h"

#include <sys/uio.h>
#include <unistd.h>

//从fd中读取的数据不知其大小，但是缓存有限，当缓存占用完了就读取到临时的栈缓存中
ssize_t Buffer::readFd(int fd, int* saveErrrno) {
    char extraBuffer[65536] = {0};
    struct iovec vec[2];
    size_t writable = writableBytes();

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
    else {//Buffer空间不够用，对Buffer扩容，将extraBuffer中的数据搬到Buffer中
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