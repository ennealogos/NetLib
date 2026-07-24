#pragma once
#include <vector>
#include <stddef.h>
#include <string>
#include <cstring>


class Buffer {
public:
    static const size_t kCheapPrepend = 8;
    static const size_t kInitialSize = 1024;

    explicit Buffer(size_t initialSize = kInitialSize)
    : buffer_(kCheapPrepend + initialSize)
    , readerIndex_(kCheapPrepend)
    , writerIndex_(kCheapPrepend){}

    size_t readableBytes() const { return writerIndex_ - readerIndex_; }
    size_t writableBytes() const { return buffer_.size() - writerIndex_; }
    size_t prependableBytes() const { return readerIndex_; } //头部剩余空间

    //返回缓冲区中可读的数据起始地址
    const char* peek() const { return begin() + readerIndex_; }
    //移动读指针
    void retrieve(size_t len) {
        if (len < readableBytes()) {
            //部分读取
            readerIndex_ += len;
        }
        else {
            //全部读取
            retrieveAll();
        }
    }
    void retrieveAll() {
        readerIndex_ = kCheapPrepend;
        writerIndex_ = kCheapPrepend;
    }

    std::string retrieveAllAsString() {
        return retrieveAsString(readableBytes());
    }

    std::string retrieveAsString(size_t len) {
        std::string result(peek(), len); //取出数据
        retrieve(len); //移动标记
        return result;
    }

    void ensureWritableBytes(size_t len) {
        if (writableBytes() < len) {
            makeSpace(len); //扩容
        }
    }

    //返回写指针
    char* beginWrite() { return begin() + writerIndex_; }
    const char* beginWrite() const { return begin() + writerIndex_; }

    void append(const char* data, size_t len) {
        ensureWritableBytes(len);
        std::copy(data, data+len, beginWrite());
        writerIndex_ += len;
    }

    void append(const std::string& str) {
        append(str.data(), str.size());
    }

    ssize_t readFd(int fd, int* saveErrno); //从fd上读取数据
    ssize_t writeFd(int fd, int* saveErrno); //通过fd发送数据

    // 查找 \r\n，返回指向 \r 的指针，未找到返回 nullptr
    const char* findCRLF() const {
        const char* crlf = std::strstr(peek(), "\r\n");
        return crlf;
    }

    // 将读指针移动到指定位置
    void retrieveUntil(const char* end) {
        if (end >= peek() && end <= beginWrite()) {
            retrieve(end - peek());
        }
    }

private:
    char* begin() { return &*buffer_.begin(); }
    const char* begin() const { return &*buffer_.begin(); }

    void makeSpace(size_t len) {
        //说明剩余空间不够用
        if (writableBytes() + prependableBytes() < len + kCheapPrepend) {
            buffer_.resize(writerIndex_ + len);
        }
        else {
            //剩余空间够用，将可读数据整体前移
            size_t readable = readableBytes();
            std::copy(begin() + readerIndex_, begin() + writerIndex_, begin() + kCheapPrepend);
            readerIndex_ = kCheapPrepend;
            writerIndex_ = readerIndex_ + readable;
        }
    }

    std::vector<char> buffer_;
    size_t readerIndex_;
    size_t writerIndex_;
};