#pragma once

#include "noncopyable.h"
#include "Timestamp.h"
#include <string>
#include <sstream>

//日志级别（按优先级排列：DEBUG 最详细 → FATAL 最严重）
enum LOGLEVEL {
    DEBUG,  // 调试信息
    INFO,   // 基本信息
    WARN,   // 警告信息
    ERROR,  // 错误信息
    FATAL,  // core dump
};

// 全局日志级别（muduo 风格：只输出 >= 该级别的日志）
extern LOGLEVEL g_logLevel;
void setLogLevel(LOGLEVEL level);

//日志类，日志直接输出到标准输出上
class Logger : noncopyable {
public:
    //构造与析构
    //Logger创建时只需要传入文件名、行号、级别，是否为系统错误
    Logger(const char* filepath, int line, LOGLEVEL level, bool isSysErr=false);
    //析构时打印日志
    ~Logger();

    //返回流，允许用户：LOG_INFO << "msg";
    std::ostream& stream() { return impl_.stream_; }

    //实际的实现类
    struct Impl {
        //构造函数
        Impl(const char* filepath, const int& line_id, const LOGLEVEL& level, const int& savedErrno);
        //格式化时间，将其转化为人类可读的时间并写入到stream_中
        void formatTime();

        std::string basename_; //文件名
        int line_id_; //行号
        LOGLEVEL level_;
        Timestamp time_; //记录日志的时间
        std::stringstream stream_; //存放要输出的信息
    };

private:
    Impl impl_;
};

//宏定义
//普通业务日志
#define LOG_INFO    Logger(__FILE__, __LINE__, INFO, false).stream()
#define LOG_WARN    Logger(__FILE__, __LINE__, WARN, false).stream()
#define LOG_ERROR   Logger(__FILE__, __LINE__, ERROR, false).stream()
#define LOG_FATAL   Logger(__FILE__, __LINE__, FATAL, false).stream()
#define LOG_DEBUG   Logger(__FILE__, __LINE__, DEBUG, false).stream()

//系统错误
//ERROR，服务出错，打印errno，但是还可以继续
#define LOG_SYSERR  Logger(__FILE__, __LINE__, ERROR, true).stream()
//FATAL，严重错误，打印errno并终止服务
#define LOG_SYSFATAL  Logger(__FILE__, __LINE__, FATAL, true).stream()