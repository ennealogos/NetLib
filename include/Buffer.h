#pragma once
#include <algorithm>
#include <vector>
#include <stddef.h>
#include <string>
#include <cstring>


class Buffer {
public:
    static const size_t kCheapPrepend = 8; // 预留空间 8B
    static const size_t kInitialSize = 1024; // 初始化时的缓存大小 1KB

    explicit Buffer(size_t initialSize = kInitialSize)
    : buffer_(kCheapPrepend + initialSize)
    , readerIndex_(kCheapPrepend)
    , writerIndex_(kCheapPrepend){}

    size_t readableBytes() const { return writerIndex_ - readerIndex_; } // 缓冲区中可读取的字节数
    size_t writableBytes() const { return buffer_.size() - writerIndex_; } // 缓冲区可直接写入的字节数（不包括头部空出的空间）
    size_t prependableBytes() const { return readerIndex_; } 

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
    // 将读指针和写指针移动到初始状态，一次奖 buffer 中所有数据读取完时调用，表示可读数据清空
    void retrieveAll() {
        readerIndex_ = kCheapPrepend;
        writerIndex_ = kCheapPrepend;
    }

    std::string retrieveAllAsString() {
        return retrieveAsString(readableBytes());
    }
    
    // 读取指定字节长度的数据，以 string 对象形式返回
    std::string retrieveAsString(size_t len) {
        std::string result(peek(), len); //取出数据
        retrieve(len); //移动标记
        return result;
    }

    // 检查剩余空间是否满足要写入的长度（不包括头部空闲区域），如果不够就扩容（将空闲内存碎片拼凑或直接扩容 buffer）
    void ensureWritableBytes(size_t len) {
        if (writableBytes() < len) {
            makeSpace(len); //扩容
        }
    }

    //返回写指针
    char* beginWrite() { return begin() + writerIndex_; }
    const char* beginWrite() const { return begin() + writerIndex_; }

    // 向 buffer 中追加数据，一般用于将暂存在栈空间的数据搬运到缓冲区中
    void append(const char* data, size_t len) {
        ensureWritableBytes(len); // 栈空间暂存的数据能否放入buffer
        std::copy(data, data+len, beginWrite());
        writerIndex_ += len;
    }
    // 向 buffer 中追加数据，string 接口的重载
    void append(const std::string& str) {
        append(str.data(), str.size());
    }

    ssize_t readFd(int fd, int* saveErrno); //从 socket fd上读取数据，写入 buffer
    ssize_t writeFd(int fd, int* saveErrno); //通过socket fd发送数据，读取 buffer

    // 查找 \r\n，返回指向 \r 的指针，未找到返回 nullptr
    const char* findCRLF() const {
        const char* readable = peek();
        size_t len = readableBytes();
        static const char CRLF[] = {'\r', '\n'};
        // 要搜索的字符串的起始指针，结束指针（最后一个字节的下一个字节位置），查找子串的起始指针，尾指针。
        const char* result = std::search(readable, readable + len, CRLF, CRLF + 2); 
        // 如果返回的指针是 readable + len ，是可读字节流的末尾指针，说明没有找到 CRLF 结束符。
        return result != readable + len ? result : nullptr; 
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