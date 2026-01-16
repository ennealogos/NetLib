#include "InetAddress.h"

#include <cstring>

InetAddress::InetAddress(uint16_t port = 0, std::string ip = "127.0.0.1") {

    ::bzero(&addr_, sizeof(addr_));
    //设置协议族
    addr_.sin_family = AF_INET;
    //htons: Host TO Network Short (主机字节序 -> 网络字节序)
    addr_.sin_port = htons(port);
    // inet_pton: 文本 IP -> 二进制网络字节序
    ::inet_pton(AF_INET, ip.c_str(), &addr_.sin_addr.s_addr);
}

std::string InetAddress::toIp() const {
    char buf [64];
    ::bzero(buf, sizeof(buf));
    ::inet_ntop(AF_INET, &addr_.sin_addr.s_addr, buf, sizeof(buf));
    return buf;
}

uint16_t InetAddress::toPort() const {
    return ::ntohs(addr_.sin_port);
}

std::string InetAddress::toIpPort() const {
    char buf[64];
    ::bzero(buf, sizeof(buf));
    ::inet_ntop(AF_INET, &addr_.sin_addr.s_addr, buf, sizeof(buf));
    size_t end = ::strlen(buf);
    uint16_t port = ::ntohs(addr_.sin_port);
    sprintf(buf + end, ":%u", port);
    return buf;
}
