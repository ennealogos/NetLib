cmake_minimum_required(VERSION 3.10)

project(netlib CXX)

# 配置头文件搜索路径
include_directories(${PROJECT_SOURCE_DIR}/include)

# 编译选项
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -Wall") # -g 让GCC产生能被GNU调试器使用的调试信息 -Wall 表示 warning all：产生所有警告信息

# 设置输出路径，可执行程序与库文件
set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)
set(LIBRARY_OUTPUT_PATH ${PROJECT_SOURCE_PATH}/lib)

# 添加子目录
add_subdirectory(src)
add_subdirectory(tests)
