cmake_minimum_required(VERSION 3.10)

project(netlib CXX)

# 配置头文件搜索路径
include_directories(${PROJECT_SOURCE_DIR}/include)

# 编译选项
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -Wall") # -g 让GCC产生能被GNU调试器使用的调试信息 -Wall 表示 warning all：产生所有警告信息

# 设置输出路径，可执行程序与库文件
# 必须放在 build 目录下：否则不同 build（如普通构建与 sanitizer 构建）
# 会互相覆盖同一份 libnetlib.a，导致链接到错误编译选项的目标文件。
set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin)
set(LIBRARY_OUTPUT_PATH ${CMAKE_BINARY_DIR}/lib)

# 添加子目录
add_subdirectory(src)
add_subdirectory(tests)
