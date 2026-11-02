#include "Logger.h"
#include "CurrentThread.h"

#include <iostream>
#include <cstring>

// 全局日志级别，默认输出所有级别
LOGLEVEL g_logLevel = DEBUG;

void setLogLevel(LOGLEVEL level) {
    g_logLevel = level;
}

//辅助函数。去掉路径，只保留文件名
const char* getBaseName(const char* filepath) {
    const char* basename = strrchr(filepath, '/');
    return basename ? basename + 1 : filepath;
}

Logger::Impl::Impl(const char* filepath, const int& line_id, const LOGLEVEL& level, const int& savedErrno)
: basename_(getBaseName(filepath))
, line_id_(line_id)
, level_(level)
, time_(Timestamp::now())
, stream_()
{
    //写入时间
    formatTime();

    //写入线程id
    stream_ << "[" << CurrentThread::tid() << "]";

    if (savedErrno != 0) {
        //strerror_tl 是一个辅助函数，把错误号转成 "Connection refused" 这种文字
        stream_ << "errno = " << savedErrno << "(" << strerror(savedErrno) << ")" << " ";
    }

    //写入日志级别
    switch (level_) {
        case INFO:  stream_ << "[INFO]";    break;
        case ERROR: stream_ << "[ERROR]";   break;
        case FATAL: stream_ << "[FATAL]";   break;
        case DEBUG: stream_ << "[DEBUG]";   break;
    }

}

//转为人类可读的时间并输出到stream_
void Logger::Impl::formatTime() {
    stream_ << time_.toString();
}

//构造函数，透传
Logger::Logger(const char* filepath, int line, LOGLEVEL level, bool isSysErr)
: impl_(filepath, line, level, isSysErr? errno : 0) 
{}


//析构函数
//在析构时，一次将所有缓存的信息输出到标准输出上
Logger::~Logger() {
    //追加文件和行号
    impl_.stream_ << " -- " << impl_.basename_ << ':' << impl_.line_id_ << '\n';

    //级别过滤：低于全局级别的日志直接丢弃
    if (impl_.level_ < g_logLevel) {
        return;
    }

    //输出到stdout
    const std::string buf(impl_.stream_.str());
    std::cout << buf << std::flush;

    //如果为FATAL，终止程序
    if (impl_.level_ == FATAL) {
        abort();
    }
}
