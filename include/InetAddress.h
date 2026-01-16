#pragma once

#include <arpa/inet.h>
#include <string>

class InetAddress {
public:
    //构造函数，默认监听任意IP地址（INADDR_ANY）
    explicit InetAddress(uint16_t port = 0, std::string ip = "127.0.0.1");
    explicit InetAddress(const sockaddr_in addr): addr_(addr) {} //通过sockaddr_in构造，一般用于Acceptor返回
    ~InetAddress(){}

    //将存储在addr_中的IP或Port从网络字节序转为主机字节序
    std::string toIp() const;
    uint16_t toPort() const;
    std::string toIpPort() const;

    // 返回/设置存储的地址与端口
    const sockaddr_in* getSockAddr() const { return &addr_; }
    void setSockAddr(const sockaddr_in& addr) { addr_ = addr; }

private:
    struct sockaddr_in addr_; //封装了socket绑定的ip地址与端口
};