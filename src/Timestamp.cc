#include "Timestamp.h"
#include <sys/time.h>

Timestamp::Timestamp() : microSecondsSinceEpoch_(0) {}

Timestamp::Timestamp(int64_t microSecondsSinceEpoch)
    : microSecondsSinceEpoch_(microSecondsSinceEpoch)
{}

Timestamp Timestamp::now()
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    int64_t seconds = tv.tv_sec;
    return Timestamp(seconds * 1000 * 1000 + tv.tv_usec);
}

std::string Timestamp::toString() const
{
    char buf[128] = {0};
    int64_t seconds = microSecondsSinceEpoch_ / 1000000;
    int64_t microseconds = microSecondsSinceEpoch_ % 1000000;
    struct tm tm_time;
    localtime_r((time_t*)&seconds, &tm_time);
    snprintf(buf, sizeof(buf), "%4d/%02d/%02d %02d:%02d:%02d.%06d",
             tm_time.tm_year + 1900,
             tm_time.tm_mon + 1,
             tm_time.tm_mday,
             tm_time.tm_hour,
             tm_time.tm_min,
             tm_time.tm_sec,
             (int)microseconds);
    return std::string(buf);
}