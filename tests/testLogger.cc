#include "Logger.h" // 注意头文件大小写，通常是 Logger.h
#include <iostream>
#include <errno.h>  // 为了手动设置 errno

int main() {
    // 1. 设置日志级别 (如果有这个接口的话，muduo通常默认是 INFO)
    // Logger::setLogLevel(Logger::INFO);

    // 2. 测试基础业务日志
    // 去掉了末尾的 \n
    LOG_INFO << "Server started, listening on port " << 8080;
    LOG_ERROR << "Invalid parameter received";
    LOG_DEBUG << "Current user count: " << 42; 

    // 3. 测试系统错误 (SYSERR)
    // 模拟场景：故意设置 errno = 2 (ENOENT: No such file or directory)
    errno = 2; 
    LOG_SYSERR << "Failed to open config file";
    // 预期输出：... [ERROR] ... errno=2(No such file or directory) Failed to open config file ...
    
    // SYSERR 只是 ERROR 级别，程序应该继续往下走
    std::cout << "--> SYSERR did not crash the program. Good!\n";

    // 4. 测试系统致命错误 (SYSFATAL)
    // 这会导致程序退出，所以放在最后
    // 模拟场景：故意设置 errno = 13 (EACCES: Permission denied)
    errno = 13;
    // LOG_SYSFATAL << "Bind port 80 failed"; 

    // 5. 测试普通致命错误 (FATAL)
    // 注意：由于上面如果有 SYSFATAL，程序就退出了，这行可能跑不到。
    // 在测试时，建议 SYSFATAL 和 FATAL 二选一进行测试，或者注释掉其中一个。
    LOG_FATAL << "Core component crashed! Aborting...";

    // 6. 这行代码永远不应该被执行，用来验证 FATAL 是否真的生效
    std::cout << "FAILURE: This line should NOT be outputted!\n";

    return 0;
}